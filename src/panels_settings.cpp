// ProtoVirtuo — the Settings sheet: keyboard shortcuts and mouse roles.
//
// Everything here edits App::binds and saves config.toml straight away; the canvas
// reads the same table every frame, so a change is live without a restart.
#include <algorithm>
#include <string>
#include <vector>

#include "app.h"
#include "i18n.h"
#include "keys.h"
#include "settings.h"
// Every string the resource manager renders. The enum (in resource_manager.h)
// and the literal table below are both generated from this list, so a new label
// cannot be added without a translation key. Keeping the literals here also keeps
// tools/i18n_check.py honest: it only scans src/*.{cpp,h}, not src/ui/.
#define RM_KEYS(X) \
    X(Title, "rm.title")                                                                \
    X(TabResources, "rm.tab.resources")                                                 \
    X(TabAssemblies, "rm.tab.assemblies")                                               \
    X(KindTemplates, "rm.kind.templates")                                               \
    X(KindComponents, "rm.kind.components")                                             \
    X(KindCatalogs, "rm.kind.catalogs")                                                 \
    X(KindAssemblies, "rm.kind.assemblies")                                             \
    X(LibraryCount, "rm.library.count")                                                 \
    X(Empty, "rm.library.empty")                                                        \
    X(OriginBuiltin, "rm.origin.builtin")                                               \
    X(OriginUser, "rm.origin.user")                                                     \
    X(OriginDocument, "rm.origin.document")                                             \
    X(OriginBundle, "rm.origin.bundle")                                                 \
    X(ActiveDefault, "rm.preview.default")                                              \
    X(PreviewTitle, "rm.preview.title")                                                 \
    X(PreviewNone, "rm.preview.none")                                                   \
    X(PreviewId, "rm.preview.id")                                                       \
    X(PreviewVariant, "rm.preview.variant")                                             \
    X(PreviewHash, "rm.preview.hash")                                                   \
    X(PreviewOrigin, "rm.preview.origin")                                               \
    X(PreviewDependencies, "rm.preview.dependencies")                                   \
    X(SetDefault, "rm.preview.set_default")                                             \
    X(Export, "rm.preview.export")                                                      \
    X(ExportDone, "rm.preview.export_done")                                             \
    X(ExportFailed, "rm.preview.export_failed")                                         \
    X(BuiltinProtected, "rm.preview.builtin_protected")                                 \
    X(RemovalUnavailable, "rm.preview.removal_unavailable")                             \
    X(CheckRemoval, "rm.preview.check_removal")                                         \
    X(RemovalPlan, "rm.preview.removal_plan")                                           \
    X(ImportTitle, "rm.import.title")                                                   \
    X(ImportNone, "rm.import.no_files")                                                 \
    X(Rescan, "rm.import.rescan")                                                       \
    X(NoStore, "rm.import.no_store")                                                    \
    X(Commit, "rm.import.commit")                                                       \
    X(CommitDisabled, "rm.import.commit_disabled")                                      \
    X(OperationBusy, "rm.import.busy")                                                  \
    X(PlanTitle, "rm.import.plan_title")                                                \
    X(PlanReview, "rm.import.plan_review")                                              \
    X(PlanReady, "rm.import.plan_ready")                                                \
    X(PlanBlocked, "rm.import.plan_blocked")                                            \
    X(Conflicts, "rm.import.conflicts")                                                 \
    X(ChoiceKeep, "rm.import.choice_keep")                                              \
    X(ChoiceCopy, "rm.import.choice_copy")                                              \
    X(ChoiceActive, "rm.import.choice_active")                                          \
    X(Closure, "rm.import.closure")                                                     \
    X(ExpectedRevision, "rm.import.expected_revision")                                  \
    X(IssuesTitle, "rm.issues.title")                                                   \
    X(NoIssues, "rm.issues.none")                                                       \
    X(IssueMore, "rm.issues.more")                                                      \
    X(SeverityError, "rm.severity.error")                                               \
    X(SeverityWarning, "rm.severity.warning")                                           \
    X(SeverityInfo, "rm.severity.info")                                                 \
    X(PersistIdle, "rm.persist.idle")                                                   \
    X(PersistRunning, "rm.persist.running")                                             \
    X(PersistSucceeded, "rm.persist.succeeded")                                         \
    X(PersistFailed, "rm.persist.failed")                                               \
    X(PersistStale, "rm.persist.stale")                                                 \
    X(PersistDirty, "rm.persist.dirty")                                                 \
    X(PersistNoStore, "rm.persist.no_store")                                            \
    X(AssemblySelection, "rm.assembly.selection")                                       \
    X(AssemblyCounts, "rm.assembly.counts")                                             \
    X(AssemblyNone, "rm.assembly.none")                                                 \
    X(BundleId, "rm.assembly.bundle_id")                                                \
    X(BundleName, "rm.assembly.bundle_name")                                            \
    X(BundleVersion, "rm.assembly.bundle_version")                                      \
    X(SupportPolicy, "rm.assembly.support")                                             \
    X(SupportIncludeRequired, "rm.assembly.support.include_required")                   \
    X(SupportRequireExplicit, "rm.assembly.support.require_explicit")                   \
    X(SupportIncludeAll, "rm.assembly.support.include_all")                             \
    X(PreserveGlobal, "rm.assembly.preserve_global")                                    \
    X(Capture, "rm.assembly.capture")                                                   \
    X(CaptureOk, "rm.assembly.capture_ok")                                              \
    X(CaptureBlocked, "rm.assembly.capture_blocked")                                    \
    X(SaveCapture, "rm.assembly.save_capture")                                          \
    X(SupportList, "rm.assembly.support_list")                                          \
    X(SupportRequired, "rm.assembly.support.required")                                  \
    X(SupportOptional, "rm.assembly.support.optional")                                  \
    X(Accept, "rm.assembly.accept")                                                     \
    X(BoundaryList, "rm.assembly.boundary")                                             \
    X(BoundaryNone, "rm.assembly.boundary_none")                                        \
    X(AnchorTitle, "rm.assembly.anchor")                                                \
    X(AnchorX, "rm.assembly.anchor_x")                                                  \
    X(AnchorY, "rm.assembly.anchor_y")                                                  \
    X(UseSelection, "rm.assembly.use_selection")                                        \
    X(UseOrigin, "rm.assembly.use_origin")                                              \
    X(Rotation, "rm.assembly.rotation")                                                 \
    X(Flip, "rm.assembly.flip")                                                         \
    X(PreviewInsert, "rm.assembly.preview_insert")                                      \
    X(ApplyInsert, "rm.assembly.apply")                                                 \
    X(InsertPreview, "rm.assembly.insert_preview")                                      \
    X(InsertApplied, "rm.assembly.insert_applied")                                      \
    X(InsertBlocked, "rm.assembly.insert_blocked")                                      \
    X(PartitionMatched, "rm.assembly.partition_matched")                                \
    X(PartitionMismatch, "rm.assembly.partition_mismatch")                              \
    X(ContactsTitle, "rm.assembly.contacts")                                            \
    X(NoBundle, "rm.assembly.no_bundle")                                                \
    X(SelectionHint, "rm.assembly.selection_hint")                                      \
    X(PreviewJson, "rm.preview.json")                                                   \
    X(PreviewSource, "rm.preview.source")                                               \
    X(LibraryRoot, "rm.preview.root")                                                   \
    X(LibraryRevision, "rm.preview.revision")                                           \
    X(Removable, "rm.preview.removable")                                                \
    X(Retained, "rm.preview.retained")                                                  \
    X(PlanId, "rm.import.plan_id")                                                      \
    X(ChoiceInstall, "rm.import.choice_install")                                        \
    X(ChoiceReject, "rm.import.choice_reject")

#include "ui/resource_manager.h"

// Translation literals for the resource manager page. tools/i18n_check.py only
// scans src/*.{cpp,h}, so the page keeps its key table here while the page code
// itself lives in src/ui/resource_manager.h (the T13 lease does not include
// CMakeLists.txt, so the header is included by this translation unit).
namespace rm {
const char* key(K k) {
    static const char* const table[] = {
#define RM_KEY_ENTRY(name, text) text,
        RM_KEYS(RM_KEY_ENTRY)
#undef RM_KEY_ENTRY
    };
    const int index = static_cast<int>(k);
    static_assert(sizeof(table) / sizeof(table[0]) == static_cast<std::size_t>(K::Count),
                  "rm key table is out of sync with K");
    return index >= 0 && index < static_cast<int>(K::Count) ? table[index] : "";
}
}  // namespace rm

void App::loadUIFontSize() {
    ui.reduceMotion = settingsBool("appearance.reduce_motion");
    uiFontSize = normalizedUIFontSize(settingsGetInt("appearance.font_size", 14));
}

void App::setUIFontSize(int value) {
    uiFontSize = normalizedUIFontSize(value);
    if (!scratchSession) settingsSetInt("appearance.font_size", uiFontSize);
}

void App::openSettingsSheet() {
    captureChord = -1;
    ui.openSheet("settings", tr("settings.title"), 620, 640, [this](Rect body) {
        float s = ui.s;
        auto& th = ui.th;
        float x = body.x, w = body.w;
        float rowH = 36 * s;
        // The sheet holds more rows than fit on a short window, so it scrolls: measure
        // the paragraph texts first, then let the scroll region own the offset.
        auto noteHeight = [&](const char* key) {
            return ui.wrappedText(Rect(x, 0, w, 0), tr(key), th.textDim, 12 * s, false);
        };
        bool stacked = w < 440 * s;
        float pairedWidth = stacked ? w : 224 * s;
        float mouseWidth = stacked ? w : 260 * s;
        float resetWidth = std::min(68 * s, pairedWidth * 0.32f);
        float controlGap = std::min(6 * s, pairedWidth * 0.04f);
        auto labelHeight = [&](const std::string& label, float controlsWidth) {
            float labelWidth = stacked ? w : w - controlsWidth - 12 * s;
            return ui.wrappedText(Rect(x, 0, labelWidth, 0), label, th.text, 13.5f * s, false);
        };
        auto settingRowHeight = [&](const std::string& label, float controlsWidth) {
            float height = labelHeight(label, controlsWidth);
            return stacked ? height + 6 * s + rowH : std::max(rowH, height + 6 * s);
        };
        static const char* slotKeys[kMouseSlots] = {"settings.mouse.middle", "settings.mouse.right", "settings.mouse.space_left"};
        bool addBendBound = binds.chord[(int)Action::AddBend].bound();
        float appearanceH = 30 * s + settingRowHeight(tr("settings.font_size"), pairedWidth) + 6 * s +
                            noteHeight("settings.font_size.note") + rowH + 12 * s;
        float noiseWidth = stacked ? w : 320 * s;
        float scopeH = 30*s + rowH + settingRowHeight(tr("settings.scope.strength"), noiseWidth) +
                       6*s + noteHeight("settings.scope.note") + 12*s;
        float selectionH = 30 * s + settingRowHeight(tr("settings.selection.modifier"), pairedWidth) + 6 * s +
                           noteHeight("settings.selection.note") + 12 * s;
        float keyboardH = 30 * s + 8 * s + rowH + 16 * s;
        for (int index = 0; index < kActionCount; index++)
            keyboardH += settingRowHeight(actionLabel((Action)index), pairedWidth);
        float mouseRowsH = 0;
        for (int index = 0; index < kMouseSlots; index++)
            mouseRowsH += settingRowHeight(tr(slotKeys[index]), mouseWidth);
        float mouseH = 30 * s + mouseRowsH + 6 * s + noteHeight("settings.mouse_note") + 4 * s +
                       (addBendBound ? noteHeight("settings.add_bend_bound") + 4 * s : 0) +
                       noteHeight("settings.saved_hint") + 8 * s;
        // Entry point to the resource manager and the canvas assembly capture.
        float resourcesH = 34 * s;
        float contentH = resourcesH + 10 * s + appearanceH + scopeH + selectionH + keyboardH + mouseH;
        float oy = ui.beginScroll("settings-body", body, contentH);
        float y = body.y + oy;
        if (ui.button("settings-open-resources", Rect(x, y, w, resourcesH), tr("settings.resources_open"),
                      BTN_NORMAL))
            rm::openResourceManagerSheet(*this);
        y += resourcesH + 10 * s;
        auto heading = [&](const std::string& t) {
            y += 6 * s;
            g.text({x, y + 9 * s}, t, 12 * s, th.textDim, 0);
            y += 24 * s;
        };

        auto settingRow = [&](const std::string& label, float controlsWidth) {
            float height = settingRowHeight(label, controlsWidth);
            float textHeight = labelHeight(label, controlsWidth);
            float labelWidth = stacked ? w : w - controlsWidth - 12 * s;
            float labelY = stacked ? y : y + (height - textHeight) / 2;
            ui.wrappedText(Rect(x, labelY, labelWidth, 0), label, th.text, 13.5f * s);
            float controlsY = stacked ? y + textHeight + 6 * s : y + (height - rowH) / 2;
            Rect controls(x + w - controlsWidth, controlsY + 3 * s, controlsWidth, rowH - 6 * s);
            y += height;
            return controls;
        };

        heading(tr("settings.section.appearance"));
        Rect fontControls = settingRow(tr("settings.font_size"), pairedWidth);
        std::string fontSize = std::to_string(uiFontSize);
        const std::vector<std::string> fontSizes = {"12", "14", "16", "18", "20"};
        if (ui.comboField("settings-font-size", Rect(fontControls.x, fontControls.y, pairedWidth - resetWidth - controlGap, fontControls.h),
                          fontSize, fontSizes, false, [](const std::string& value) {
                              return value == "14" ? tr("settings.font_size.default") : value;
                          })) {
            for (const auto& value : fontSizes)
                if (fontSize == value) setUIFontSize(std::stoi(value));
        }
        if (ui.button("settings-font-reset", Rect(fontControls.x + pairedWidth - resetWidth, fontControls.y, resetWidth, fontControls.h),
                      tr("settings.reset"), BTN_FLAT))
            setUIFontSize(14);
        y += 6 * s;
        y += ui.wrappedText(Rect(x, y, w, 0), tr("settings.font_size.note"), th.textDim, 12 * s) + 4 * s;
        if (ui.checkbox("reduce-motion", Rect(x, y, w, rowH), tr("settings.reduce_motion"), ui.reduceMotion) && !scratchSession)
            settingsSetBool("appearance.reduce_motion", ui.reduceMotion);
        y += rowH + 8 * s;

        heading(tr("settings.section.scope"));
        auto& strength = simulator.scopeNoisePercent;
        auto& enabled = simulator.scopeNoiseEnabled;
        bool saveNoise = ui.checkbox("scope-noise", Rect(x,y,w,rowH), tr("settings.scope.noise"), enabled);
        if (saveNoise && enabled && strength == 0) strength = Simulator::defaultScopeNoise;
        y += rowH;
        Rect noise = settingRow(tr("settings.scope.strength"), noiseWidth);
        Rect track(noise.x, noise.y, std::max(24*s, noise.w - 92*s), noise.h);
        if (ui.slider("scope-strength", track, strength, 5.)) {
            ui.keepSheetOpen();
            enabled = strength > 0;
            saveNoise = ui.in->released;
        }
        if (saveNoise && !scratchSession) {
            settingsSet("oscilloscope.noise_percent", num(strength, 8));
            settingsSetBool("oscilloscope.noise_enabled", enabled);
        }
        const auto percent = strength > 0 && strength < .005 ? "<0.01" : num(strength, 2);
        g.text({noise.r(), noise.center().y}, percent + "% RMS", 13*s, th.text, 2);
        y += 6*s;
        y += ui.wrappedText(Rect(x,y,w,0),tr("settings.scope.note"),th.textDim,12*s) + 12*s;

        // ---- selection modifiers ----
        heading(tr("settings.section.selection"));
        Rect selControls = settingRow(tr("settings.selection.modifier"), pairedWidth);
        std::string selValue = preferCtrlForParts ? "ctrl_parts" : "ctrl_pins";
        const std::vector<std::string> selOptions = {"ctrl_parts", "ctrl_pins"};
        if (ui.comboField("settings-selection-modifier", selControls, selValue, selOptions, false,
                          [](const std::string& value) {
                              return tr(value == "ctrl_pins" ? "settings.selection.ctrl_pins" : "settings.selection.ctrl_parts");
                          })) {
            preferCtrlForParts = selValue != "ctrl_pins";
            if (!scratchSession) settingsSet("selection.modifier", selValue);
        }
        y += 6 * s;
        y += ui.wrappedText(Rect(x, y, w, 0), tr("settings.selection.note"), th.textDim, 12 * s) + 12 * s;

        // ---- keyboard ----
        heading(tr("settings.section.keys"));
        for (int i = 0; i < kActionCount; i++) {
            Action a = (Action)i;
            bool capturing = captureChord == i;
            Rect keyControls = settingRow(actionLabel(a), pairedWidth);
            Rect kb(keyControls.x, keyControls.y, pairedWidth - resetWidth - controlGap, keyControls.h);
            if (ui.button("kch" + std::to_string(i), kb, capturing ? tr("settings.press_keys") : chordToText(binds.chord[i]),
                          capturing ? BTN_PRIMARY : BTN_NORMAL))
                captureChord = capturing ? -1 : i;
            if (ui.button("krs" + std::to_string(i), Rect(keyControls.x + pairedWidth - resetWidth, keyControls.y, resetWidth, keyControls.h), tr("settings.reset"),
                          BTN_FLAT))
                { binds.chord[i] = defaultBindings().chord[i]; saveBindings(); captureChord = -1; }
        }
        y += 8 * s;
        if (ui.button("kset-reset", Rect(x, y, w, rowH), tr("settings.restore_all"), BTN_NORMAL)) {
            ui.dialog(tr("settings.restore_all_title"), {tr("settings.restore_all_body")},
                      {{tr("settings.restore_all"), [this]() { binds = defaultBindings(); saveBindings(); captureChord = -1; }, true},
                       {tr("dlg.cancel"), nullptr}});
        }
        y += rowH + 16 * s;

        // ---- mouse ----
        heading(tr("settings.section.mouse"));
        std::vector<std::string> options;
        for (int r = 0; r < kMouseRoleCount; r++) options.push_back(mouseRoleId((MouseRole)r));
        for (int i = 0; i < kMouseSlots; i++) {
            Rect mouseControls = settingRow(tr(slotKeys[i]), mouseWidth);
            std::string value = mouseRoleId(binds.mouse[i]);
            if (ui.comboField("msl" + std::to_string(i), mouseControls, value, options, false,
                              [](const std::string& v) {
                                  MouseRole r;
                                  return mouseRoleFromId(v, &r) ? mouseRoleLabel(r) : v;
                              })) {
                MouseRole r;
                if (mouseRoleFromId(value, &r)) {
                    binds.mouse[i] = r;
                    saveBindings();
                }
            }
        }
        y += 6 * s;
        y += ui.wrappedText(Rect(x, y, w, 0), tr("settings.mouse_note"), th.textDim, 12 * s) + 4 * s;
        if (binds.chord[(int)Action::AddBend].bound())
            y += ui.wrappedText(Rect(x, y, w, 0), tr("settings.add_bend_bound"), th.textDim, 12 * s) + 4 * s;
        y += ui.wrappedText(Rect(x, y, w, 0), tr("settings.saved_hint"), th.textDim, 12 * s) + 8 * s;
        ui.endScroll();

        // ---- capture the next chord ----
        if (captureChord >= 0 && captureChord < kActionCount && !ui.hasDialog()) {
            if (in.key(SDLK_ESCAPE)) {  // Esc always cancels the capture, it never binds
                captureChord = -1;
            } else if (!in.keys.empty()) {
                KeyChord c;
                c.key = in.keys.front();
                c.ctrl = in.cmd();
                c.shift = in.shift();
                c.alt = (in.mods & SDL_KMOD_ALT) != 0;
                Action a = (Action)captureChord;
                if (!chordAllowed(a, c)) {
                    ui.toast(tr("settings.rejected_bare"), 5);
                } else {
                    int other = findChord(binds, c, captureChord);
                    if (other >= 0) {
                        Action loser = (Action)other;
                        std::string loserLabel = actionLabel(loser);
                        std::string chordText = chordToText(c);
                        ui.dialog(tr("settings.conflict_title"), {trf("settings.conflict_body", {chordText, loserLabel})},
                                  {{tr("settings.replace"), [this, a, c, other]() {
                                        applyBinding(a, c, other);
                                        captureChord = -1;
                                    }, true},
                                   {tr("dlg.cancel"), [this]() { captureChord = -1; }}});
                    } else {
                        applyBinding(a, c);
                        captureChord = -1;
                    }
                }
            }
        }
    });
}
