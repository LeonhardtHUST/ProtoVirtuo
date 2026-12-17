// Panels: top bar + menus, parts bin, inspector, bottom toolbar, canvas overlays.
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "app.h"
#include "wire_path.h"
#include "colorcode.h"
#include "i18n.h"
#include "logo.h"
#include "partmodels.h"


void App::openInstrument(int pid) {
    const auto* p = doc.part(pid);
    if (!p || readOnly) return;
    if (p->type == "utp1306") openSupply(pid);
    if (p->type == "sdg1032x") openGenerator(pid);
    if (p->type == "tbs1052b") openScope(pid);
    if (p->type == "sds824xhd") openSds(pid);
}

namespace {
MenuItem item(const std::string& l, std::function<void()> a, const std::string& sc = "", bool enabled = true, bool checked = false) {
    MenuItem m;
    m.label = l;
    m.action = std::move(a);
    m.shortcut = sc;
    m.enabled = enabled;
    m.checked = checked;
    return m;
}
MenuItem sub(const std::string& l, std::vector<MenuItem> children, bool enabled = true) {
    MenuItem m;
    m.label = l;
    m.children = std::move(children);
    m.enabled = enabled;
    return m;
}
std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// A normal button with a fixed-size icon on the left and the label right after it,
// both vertically centred. The rotate labels used to carry their arrow glyphs (one
// prefix, one suffix), which made the two buttons look uneven.
bool iconLabelButton(UI& ui, Gfx& g, const std::string& id, Rect r, const char* icon, const std::string& label,
                     bool enabled, const std::string& tip) {
    bool clicked = ui.button(id, r, "", BTN_NORMAL, false, enabled);
    float s = ui.s;
    uint32_t col = enabled ? ui.th.text : withAlpha(ui.th.textDim, 120);
    float px = std::min(17 * s, std::max(8 * s, r.h - 14 * s));
    float gx = r.x + 8 * s;
    g.text({gx, r.center().y}, icon, px, col, 0);
    float tx = gx + g.textWidth(icon, px) + 5 * s;
    g.text({tx, r.center().y}, g.ellipsize(label, 12.5f * s, r.r() - tx - 6 * s), 12.5f * s, col, 0);
    ui.tooltip(r, tip);
    return clicked;
}
#if defined(__APPLE__)
const char* kCmd = "⌘";
#else
const char* kCmd = "Ctrl+";
#endif
std::string sc(const char* k) { return std::string(kCmd) + k; }
}  // namespace

// ---------------------------------------------------------------------------
// Menus
// ---------------------------------------------------------------------------

std::vector<MenuItem> App::fileMenu() {
    std::vector<MenuItem> ex;
    for (size_t i = 0; i < examples().size(); i++) {
        // Example titles double as document titles, so the key is derived from the
        // English text rather than an index that shifts when examples are added.
        std::string key = "ex." + slugify(examples()[i].title) + ".title";
        std::string label = i18n::exists(key.c_str()) ? tr(key) : examples()[i].title;
        ex.push_back(item(label, [this, i]() { loadExample(i); }));
    }
    std::vector<MenuItem> exp = {
        item(tr("export.video"), [this]() { videoView = view; openVideoSheet(); }),
        MenuItem::sep(),
        item(tr("export.gerber"), [this]() { exportFile("gerber"); }, "", doc.multiView),
        item(tr("export.svg"), [this]() { exportFile("svg"); }),
        item(tr("export.png"), [this]() { exportFile("png"); }),
        MenuItem::sep(),
        item(tr("export.bom"), [this]() { exportFile("bom"); }),
        item(tr("export.netlist"), [this]() { exportFile("netlist"); }),
        item(tr("export.spice"), [this]() { exportFile("spice"); }),
    };
    std::vector<MenuItem> m = {
        item(tr("menu.file.new"), [this]() { newDoc(); }, sc("N")),
        item(tr("menu.file.open"), [this]() { openDialog(); }, sc("O")),
        sub(tr("menu.file.examples"), ex),
        MenuItem::sep(),
        item(tr("menu.file.save"), [this]() { save(); }, sc("S")),
        item(tr("menu.file.save_as"), [this]() { saveAs(); }, sc("⇧S")),
        item(tr("menu.file.embed"), [this]() { openEmbedSheet(); }),
        MenuItem::sep(),
        item(tr("menu.file.history"), [this]() { openHistory(); }, sc("⇧H")),
        item(tr("menu.file.commit"), [this]() { openCommitSheet(); }, sc("⇧K")),
        githubConnected() ? item(trf("menu.file.github_account", {gh.login}), [this]() { openGitHubAccount(); })
                          : item(tr("menu.file.github_connect"), [this]() { openGitHubAccount(); }),
        MenuItem::sep(),
        sub(tr("menu.file.export"), exp),
        item(tr("menu.file.import_part"), [this]() { importPartDialog(); }),
        item(tr("menu.file.import_fritzing"), [this]() { importFritzingDialog(false); }),
    };
#if !defined(SDL_PLATFORM_IOS) && !defined(SDL_PLATFORM_ANDROID)
    m.push_back(MenuItem::sep());
    m.push_back(item(tr("menu.file.quit"), [this]() {
        SDL_Event e;
        e.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&e);
    }, sc("Q")));
#endif
    return m;
}

std::vector<MenuItem> App::editMenu() {
    bool any = !selParts.empty() || !selWires.empty() || !selNotes.empty() || !selAnnos.empty();
    MenuItem annos;
    annos.label = tr("menu.edit.add_anno");
    annos.children.push_back(item(tr("anno.kind.rect"), [this]() { addAnno(AnnoKind::Rect); }));
    annos.children.push_back(item(tr("anno.kind.line"), [this]() { addAnno(AnnoKind::Line); }));
    annos.children.push_back(item(tr("anno.kind.circle"), [this]() { addAnno(AnnoKind::Circle); }));
    annos.children.push_back(item(tr("anno.kind.text"), [this]() { addAnno(AnnoKind::Text); }));
    annos.children.push_back(MenuItem::sep());
    annos.children.push_back(item(tr("menu.edit.add_image"), [this]() { insertImageDialog(); }));
    std::vector<MenuItem> m = {
        item(tr("menu.edit.undo"), [this]() { undo(); }, sc("Z"), !undoStack.empty()),
        item(tr("menu.edit.redo"), [this]() { redo(); }, sc("⇧Z"), !redoStack.empty()),
        MenuItem::sep(),
        item(tr("menu.edit.cut"), [this]() { copySelection(true); }, sc("X"), any),
        item(tr("menu.edit.copy"), [this]() { copySelection(false); }, sc("C"), any),
        item(tr("menu.edit.paste"), [this]() { paste(); }, sc("V")),
        item(tr("menu.edit.duplicate"), [this]() { duplicate(); }, sc("D"), any),
        item(tr("menu.edit.delete"), [this]() { deleteSelection(); }, "Del", any),
        MenuItem::sep(),
        item(tr("menu.edit.select_all"), [this]() { selectAll(); }, sc("A")),
        item(tr("menu.edit.add_note"), [this]() { addNote(); }),
        annos,
    };
    return m;
}

std::vector<MenuItem> App::partMenu() {
    bool any = !selParts.empty();
    return {
        item(tr("menu.part.rotate_cw"), [this]() { rotateSelection(1); }, rotationHint(binds), any),
        item(tr("menu.part.rotate_ccw"), [this]() { rotateSelection(-1); }, rotationHint(binds,true), any),
        item(tr("menu.part.flip"), [this]() { flipSelection(); }, "F", any),
        MenuItem::sep(),
        item(tr("menu.part.front"), [this]() { bringToFront(true); }, "", any),
        item(tr("menu.part.back"), [this]() { bringToFront(false); }, "", any),
        MenuItem::sep(),
        item(tr("menu.part.export_def"), [this]() { exportFile("part"); }, "", selParts.size() == 1),
        item(tr("menu.part.import"), [this]() { importPartDialog(); }),
        MenuItem::sep(),
        item(tr("menu.part.use_look"), [this]() { importFritzingDialog(true); }, "", selectionCanTakeLook()),
        item(tr("menu.part.own_look"), [this]() { removeLookFromSelection(); }, "", selectionHasLook()),
    };
}

std::vector<MenuItem> App::viewMenu() {
    auto scaleItem = [this](const std::string& l, float v) { return item(l, [this, v]() { userScale = v; }, "", true, std::fabs(userScale - v) < 0.01f); };
    // One entry per compiled-in/loaded pack, labelled in its own language.
    std::vector<MenuItem> langs;
    for (auto& l : i18n::languages()) {
        std::string code = l.code;
        langs.push_back(item(l.nativeName, [this, code]() { setLanguage(code); }, "", true, i18n::lang() == code));
    }
    return {
        item(tr("menu.view.breadboard"), [this]() { setView(BB); }, sc("1"), true, view == BB),
        item(tr("menu.view.schematic"), [this]() { setView(SCH); }, sc("2"), doc.multiView, view == SCH),
        item(tr("menu.view.pcb"), [this]() { setView(PCB); }, sc("3"), doc.multiView, view == PCB),
        item(tr("menu.view.multi_view"), [this]() {
            checkpoint();
            doc.multiView = !doc.multiView;
            changed();
            ensureConn();
        }, "", !readOnly, doc.multiView),
        MenuItem::sep(),
        item(tr("menu.view.zoom_in"), [this]() { zoomAt(1.25f, rCanvas.center()); }, "+"),
        item(tr("menu.view.zoom_out"), [this]() { zoomAt(0.8f, rCanvas.center()); }, "−"),
        item(tr("tip.rotate_view"), [this]() { rotateViewLeft(); }),
        item(tr("menu.view.fit"), [this]() { fitView(view, rCanvas); }, "0"),
        MenuItem::sep(),
        item(tr("menu.view.show_grid"), [this]() { showGrid = !showGrid; }, "", true, showGrid),
        item(tr("menu.view.snap"), [this]() { snapToGrid = !snapToGrid; }, "", true, snapToGrid),
        item(tr("menu.view.ratsnest"), [this]() { showRatsnest = !showRatsnest; }, "", true, showRatsnest),
        item(tr("menu.view.labels"), [this]() { showPartLabels = !showPartLabels; }, "", true, showPartLabels),
        MenuItem::sep(),
        sub(tr("menu.view.interface_size"), {scaleItem(tr("menu.view.scale.small"), 0.85f), scaleItem(tr("menu.view.scale.normal"), 1.0f),
                                            scaleItem(tr("menu.view.scale.large"), 1.2f), scaleItem(tr("menu.view.scale.xl"), 1.45f)}),
        sub(tr("menu.view.language"), langs),
        MenuItem::sep(),
        item(tr("menu.view.settings"), [this]() { openSettingsSheet(); }),
    };
}

std::vector<MenuItem> App::routingMenu() {
    std::vector<MenuItem> widths;
    const char* widthKeys[] = {"menu.routing.width.xthin", "menu.routing.width.thin", "menu.routing.width.standard",
                               "menu.routing.width.thick", "menu.routing.width.xthick"};
    const float widthValues[] = {8, 12, 24, 32, 48};
    for (int i = 0; i < 5; i++) {
        float v = widthValues[i];
        widths.push_back(item(tr(widthKeys[i]), [this, v]() { doc.rules.traceWidth = v; changed(); }, "", true, std::fabs(doc.rules.traceWidth - v) < 0.1f));
    }
    return {
        item(tr("menu.routing.click"), [this]() { toggleClickRouting(); }, "Shift+W", !readOnly, clickRouting),
        item(tr("wire.freehand"), [this]() {
            bool enable = !drawFreehand;
            clickRouting = false;
            route = {};
            setTool(TOOL_SELECT);
            drawFreehand = enable;
        }, "Alt + Drag", !readOnly && supportsFreehand(view), drawFreehand),
        item(tr("menu.routing.auto_color"), [this]() { autoWireColor = !autoWireColor; saveWirePrefs(BB); }, "", view == BB, autoWireColor),
        MenuItem::sep(),
        item(tr("menu.routing.tidy"), [this]() { tidyCommand(); }, "T"),
        item(tr("menu.routing.tidy_auto"), [this]() { autoTidy = !autoTidy; }, "", true, autoTidy),
        MenuItem::sep(),
        item(tr("menu.routing.autoroute"), [this]() { setView(PCB); runAutoroute(); }, "", doc.multiView),
        item(tr("menu.routing.autowire_bb"), [this]() { runBreadboardAutoroute(); }, "", true, view == BB),
        item(tr("menu.routing.clear"), [this]() {
            checkpoint();
            doc.wires.erase(std::remove_if(doc.wires.begin(), doc.wires.end(), [](const Wire& w) { return w.view == PCB && w.autorouted; }), doc.wires.end());
            changed();
        }, "", doc.multiView),
        item(tr("menu.routing.drc"), [this]() { setView(PCB); runDrc(); }, "", doc.multiView),
        MenuItem::sep(),
        sub(tr("menu.routing.active_layer"), {item(tr("menu.routing.layer.top"), [this]() { activeLayer = TOP; }, "", true, activeLayer == TOP),
                                              item(tr("menu.routing.layer.bottom"), [this]() { activeLayer = BOTTOM; }, "", true, activeLayer == BOTTOM)}, doc.multiView),
        sub(tr("menu.routing.trace_width"), widths, doc.multiView),
    };
}

std::vector<MenuItem> App::helpMenu() {
    return {
        item(tr("menu.help.shortcuts"), [this]() { showShortcuts(); }),
        item(tr("menu.help.dez_format"), [this]() {
            ui.dialog(tr("dlg.dez_format.title"), {tr("dlg.dez_format.p1"), "", tr("dlg.dez_format.p2"), "", tr("dlg.dez_format.p3")}, {});
        }),
        item(tr("menu.help.about"), [this]() { showAbout(); }),
    };
}

std::vector<MenuItem> App::allMenus() {
    return {sub(tr("menu.title.file"), fileMenu()), sub(tr("menu.title.edit"), editMenu()), sub(tr("menu.title.part"), partMenu()),
            sub(tr("menu.title.view"), viewMenu()), sub(tr("menu.title.routing"), routingMenu()), sub(tr("menu.title.tools"), toolsMenu()),
     sub(tr("menu.title.help"), helpMenu())};
}

// ---------------------------------------------------------------------------
// Top bar
// ---------------------------------------------------------------------------

void App::drawTopBar() {
    float s = ui.s;
    Rect r = rTop;
    g.fillRect(Rect(0, 0, (float)winW, r.b()), ui.th.panel2);
    g.fillRect({0, r.b() - std::max(1.f, s), (float)winW, std::max(1.f, s)}, ui.th.border);
    float x = r.x + 8 * s;
    float h = 36 * s, y = r.y + (r.h - h) / 2;
    if (compact) {
        Rect mb(x, y, h, h);
        if (ui.iconButton("menu", mb, "menu", "", false, true, tr("tip.menu"))) ui.openMenu(mb, allMenus());
        x += h + 6 * s;
    } else {
        // logo mark
        Vec2 c(x + 14 * s, r.center().y);
        drawLogo(g, Rect(c.x - 15 * s, c.y - 15 * s, 30 * s, 30 * s));
        x += 34 * s;
        // Ids stay numeric so a language switch cannot disturb button state.
        const char* nameKeys[] = {"menu.title.file", "menu.title.edit", "menu.title.part",
                                  "menu.title.view", "menu.title.routing.short", "menu.title.tools", "menu.title.help"};
        for (int i = 0; i < 7; i++) {
            const std::string& name = tr(nameKeys[i]);
            float w = g.textWidth(name, 14 * s) + 20 * s;
            Rect b(x, y, w, h);
            if (ui.button("mnu" + std::to_string(i), b, name, BTN_FLAT)) {
                std::vector<MenuItem> m = i == 0 ? fileMenu() : i == 1 ? editMenu() : i == 2 ? partMenu() : i == 3 ? viewMenu() : i == 4 ? routingMenu() : i == 5 ? toolsMenu() : helpMenu();
                ui.openMenu(b, m);
            }
            x += w;
        }
    }
    // view tabs (segmented control)
    const char* fullKeys[] = {"view.breadboard", "view.schematic", "view.pcb"};
    const char* shortKeys[] = {"tab.bread", "tab.schem", "view.pcb"};
    const int tabs = doc.multiView ? NUM_VIEWS : 1;
    // Reserve undo/redo first. The title yields space before view controls.
    float avail = std::max(0.f,r.r()-x-108*s);
    float tabW = std::min(128*s,avail/tabs);
    bool useShort = tabW < 98*s;
    float tx = x+10*s+std::clamp(r.center().x-x-10*s-tabW*tabs/2,0.f,std::max(0.f,avail-tabW*tabs));
    Rect seg(tx-3*s,y,tabW*tabs+6*s,h);
    if (doc.multiView) g.fillRoundRect(seg,10*s,ui.th.border);
    else ui.tooltip(seg,tr("toast.multi_view"));
    for (int v=0;v<tabs;v++) {
        Rect b(tx+tabW*v,y+3*s,tabW,h-6*s);
        bool selected = view==v;
        auto id = std::string("tab")+viewKey(v);
        if (doc.multiView) {
            if (ui.button(id,b,"",BTN_FLAT)) setView(v);
            float selectedAmount = ui.transition(id+"-active",selected);
            if (selected || selectedAmount>0)
                g.fillRoundRect(b,7*s,withAlpha(ui.th.button,selected ? 255 : (int)(195*selectedAmount)));
        }
        auto name = tr(useShort ? shortKeys[v] : fullKeys[v]);
        g.text(b.center(),g.ellipsize(name,14*s,b.w-4*s),14*s,selected ? ui.th.text : ui.th.textDim,1);
    }
    // right side: title + undo/redo
    float rx = r.r() - 8 * s;
    Rect redoR(rx - h, y, h, h);
    Rect undoR(rx - 2 * h - 4 * s, y, h, h);
    if (ui.iconButton("redo", redoR, "redo", "", false, !redoStack.empty(), tr("tip.redo"))) redo();
    if (ui.iconButton("undo", undoR, "undo", "", false, !undoStack.empty(), tr("tip.undo"))) undo();
    if (!compact) {
        float right = undoR.x-16*s;
        float maxW = std::min(210*s,right-seg.r()-12*s);
        if (maxW>24*s) {
            auto title = g.ellipsize(doc.title,14*s,maxW);
            g.text({right,r.center().y},title,14*s,ui.th.textDim,2);
            if (title!=doc.title) ui.tooltip({right-maxW,y,maxW,h},doc.title);
        }
        if (dirty()) g.fillCircle({right+8*s,r.center().y},3*s,ui.th.accent);
    }
}

// ---------------------------------------------------------------------------
// Parts bin
// ---------------------------------------------------------------------------

void App::drawPartsBin(Rect r) {
    float s = ui.s;
    // the registry holds the installed library plus the parts a project embeds;
    // refresh here so an import or a delete shows up immediately
    customEntries = customPartEntries();
    g.fillRect(r, ui.th.panel);
    g.fillRect({r.x, r.y, std::max(1.f, s), r.h}, ui.th.border);
    float pad = 12*s;
    float y = r.y+10*s;
    if (compact) {
        g.text({r.x + pad + 2 * s, y + 11 * s}, tr("tb.parts"), 16 * s, ui.th.text, 0);
        Rect cb(r.r() - 40 * s, y - 4 * s, 32 * s, 32 * s);
        if (ui.iconButton("closeparts", cb, "close", "")) drawerParts = false;
    } else {
        drawRightTabs(r, y);
    }
    y += 30 * s;
    Rect sf(r.x + pad, y, r.w - 2 * pad, 34 * s);
    ui.textField("partsearch", sf, search, tr("bin.search"), true);
    y += 42 * s;

    // category dropdown (the catalog has too many categories for chips).
    // The value stays the English category name (it is what filtering compares
    // against); only the label drawn is translated.
    std::vector<std::string> cats = {"All parts"};
    for (auto& c : partCategories()) cats.push_back(c);
    if (!customEntries.empty()) cats.push_back("Custom");
    std::string cur = category == -1 ? "All parts" : category == -2 ? "Custom" : partCategories()[(size_t)category];
    auto catLabel = [](const std::string& v) -> std::string {
        if (v == "All parts") return tr("bin.all_parts");
        if (v == "Custom") return tr("bin.custom");
        std::string key = "cat." + slugify(v);
        return i18n::exists(key.c_str()) ? tr(key) : v;
    };
    if (ui.comboField("catdd", Rect(r.x + pad, y, r.w - 2 * pad, 34 * s), cur, cats, false, catLabel)) {
        category = -1;
        if (cur == "Custom") category = -2;
        for (size_t i = 0; i < partCategories().size(); i++) if (partCategories()[i] == cur) category = (int)i;
    }
    y += 44 * s;

    // entries
    // built-in entries first, then this design's custom parts (no per-frame copy of the library)
    const std::vector<LibEntry>& lib = partLibrary();
    auto entryAt = [&](size_t i) -> const LibEntry& { return i < lib.size() ? lib[i] : customEntries[i - lib.size()]; };
    size_t total = lib.size() + customEntries.size();
    static std::vector<std::string> hay;  // lower-cased search text per built-in entry
    static std::string hayLang;
    if (hay.size() != lib.size() || hayLang != i18n::lang()) {
        hayLang = i18n::lang();
        hay.clear();
        for (auto& e : lib) {
            // match the English title and its translation, so "LED" and "发光二极管" both work
            std::string t = e.title + "\x1f" + entryTitle(e) + "\x1f" + e.type + "\x1f" + e.category;
            // part numbers are how people search: "NE555" should find the 555 timer
            Props m = mergedProps(e.type, e.props);
            auto part = m.find("part");
            if (part != m.end()) t += "\x1f" + part->second;
            hay.push_back(lower(t));
        }
    }
    std::vector<int> shown;
    std::string q = lower(search);
    for (size_t i = 0; i < total; i++) {
        const LibEntry& e = entryAt(i);
        bool isCustom = i >= lib.size();
        if (category == -2 && !isCustom) continue;
        if (category >= 0 && e.category != partCategories()[(size_t)category]) continue;
        if (!q.empty() && (isCustom ? lower(e.title + "\x1f" + entryTitle(e) + "\x1f" + e.type + "\x1f" + e.category) : hay[i]).find(q) == std::string::npos) continue;
        shown.push_back((int)i);
    }
    Rect area(r.x, y, r.w, r.b() - y);
    float cellW = 88 * s, cellH = 100 * s;
    int cols = std::max(2, (int)((area.w - pad) / cellW));
    cellW = (area.w - pad * 2) / (float)cols;
    int rows = ((int)shown.size() + cols - 1) / cols;
    float contentH = rows * cellH + pad;
    float oy = ui.beginScroll("bin", area, contentH);
    for (size_t k = 0; k < shown.size(); k++) {
        int idx = shown[k];
        const LibEntry& e = entryAt((size_t)idx);
        Rect cell(area.x + pad + 2*s + (float)(k % cols) * cellW, area.y + oy + (float)(k / cols) * cellH, cellW - 4 * s, cellH - 4 * s);
        if (cell.b() < area.y || cell.y > area.b()) continue;
        std::string id = "bin" + std::to_string(idx);
        bool clicked = ui.button(id, cell, "", BTN_FLAT);
        PartDefPtr def = getPartDef(e.type, e.props);
        Rect ir(cell.x + 10 * s, cell.y + 6 * s, cell.w - 20 * s, cell.h - 44 * s);
        if (def) drawPartIcon(def, ir);
        auto lines = wrapText(g,entryTitle(e),12*s,cell.w-8*s);
        if (lines.size()>2) lines[1] = g.ellipsize(lines[1]+"…",12*s,cell.w-8*s);
        for (size_t li=0; li<lines.size() && li<2; ++li)
            g.text({cell.center().x,cell.b()-29*s+li*15*s},lines[li],12*s,ui.th.text,1);
        ui.tooltip(cell, def ? partTitle(*def) + " — " + partDesc(*def) : entryTitle(e));
        // right-click a part: inspect, export or (for an installed model) delete it
        if (in.rightPressed && cell.contains(in.mouse) && !ui.blocking()) {
            bool custom = idx >= (int)lib.size();
            std::string type = e.type;
            auto item = [](const std::string& label, std::function<void()> action) {
                MenuItem mi;
                mi.label = label;
                mi.action = std::move(action);
                return mi;
            };
            std::vector<MenuItem> menu;
            menu.push_back(item("Model Info…", [this, type]() { showPartModelInfo(type); }));
            menu.push_back(item("Export Model…", [this, type]() { exportPartModelDialog(type); }));
            PartModel installed;
            if (custom && userPartModel(type, installed)) {
                menu.push_back(MenuItem::sep());
                menu.push_back(item("Delete from Library", [this, type]() { deletePartModelConfirm(type); }));
            }
            ui.openMenu(Rect(in.mouse.x, in.mouse.y, 0, 0), menu);
        }
        // start dragging onto the canvas (mouse); touch uses tap-to-add
        if (!in.touch && in.down && binDrag < 0 && cell.contains(in.pressPos) && area.contains(in.pressPos) && dist(in.mouse, in.pressPos) > 6 * s && !ui.blocking())
            binDrag = idx;
        if (clicked && binDrag < 0) {
            Vec2 at = toWorld(rCanvas.center());
            addPart(e, at);
            if (compact) drawerParts = false;
            ui.toast(trf("bin.added", {def ? partTitle(*def) : entryTitle(e)}));
        }
    }
    ui.endScroll();
    if (shown.empty()) g.text({area.center().x, area.y + 30 * s}, trf("bin.no_match", {search}), 13 * s, ui.th.textDim, 1);

    if (binDrag >= 0 && in.released) {
        if (rCanvas.contains(in.mouse) && !(compact && rRight.contains(in.mouse)) && binDrag < (int)total) addPart(entryAt((size_t)binDrag), toWorld(in.mouse));
        binDrag = -1;
    }
}

// ---------------------------------------------------------------------------
// Inspector
// ---------------------------------------------------------------------------

static bool editableProp(const PropDef& pd) {
    static const char* keys[] = {"resistance", "capacitance", "inductance", "voltage", "frequency", "net", "outputs", "width", "height", "part", "wiper", "light", "chip label", "pin names", "pins", "diameter"};
    if (pd.options.empty()) return true;
    for (auto* k : keys) if (pd.key == k) return true;
    return false;
}

void App::drawInspector(Rect r) {
    float s = ui.s;
    g.fillRect(r, ui.th.panel);
    g.fillRect({r.x, r.y, std::max(1.f, s), r.h}, ui.th.border);
    g.fillRect({r.x, r.y, r.w, std::max(1.f, s)}, ui.th.border);
    float pad = 12 * s;
    g.text({r.x + pad, r.y + 22 * s}, tr("insp.title"), 16 * s, ui.th.text, 0);
    if (compact) {
        Rect cb(r.r() - 40 * s, r.y + 6 * s, 32 * s, 32 * s);
        if (ui.iconButton("closeinsp", cb, "close", "")) drawerInspector = false;
    }
    Rect area(r.x, r.y + 42 * s, r.w, r.h - 42 * s);
    static float lastH = 400;
    float oy = ui.beginScroll("inspector", area, lastH);
    float x = area.x + pad, w = area.w - 2 * pad;
    float y = area.y + oy + 4 * s;
    float rowH = 34 * s;
    auto heading = [&](const std::string& t) {
        y += 8 * s;
        g.text({x, y + 9 * s}, t, 12 * s, ui.th.textDim, 0);
        y += 22 * s;
    };
    float lw = std::min(110*s,w*.38f);
    auto label = [&](const std::string& t) {
        float height = rowH-4*s;
        auto shown = g.ellipsize(t,13*s,lw-8*s);
        g.text({x,y+height/2},shown,13*s,ui.th.textDim,0);
        if (shown!=t) ui.tooltip({x,y,lw,height},t);
    };

    size_t nsel = selParts.size() + selWires.size() + selNotes.size() + selAnnos.size();
    if (nsel == 1 && selParts.size() == 1) {
        PartInst* p = doc.part(*selParts.begin());
        if (p) {
            int pid = p->id;
            Rect icon(x, y, 72 * s, 72 * s);
            g.fillRoundRect(icon, 8 * s, rgba(255, 255, 255));
            g.strokeRoundRect(icon, 8 * s, std::max(1.f, s), ui.th.border);
            drawPartIcon(p->def, icon.inset(6 * s));
            Rect info(x+84*s,y,w-84*s,72*s);
            auto title = partTitle(*p->def);
            auto details = p->label + " / " + partCategory(*p->def);
            g.text({info.x,y+24*s},g.ellipsize(title,16*s,info.w),16*s,ui.th.text,0);
            g.text({info.x,y+48*s},g.ellipsize(details,13*s,info.w),13*s,ui.th.textDim,0);
            ui.tooltip(info,title+"\n"+details);
            y += 82 * s;
            if (p->benchInstrument() && !readOnly) {
                if (ui.button("instrument-panel", Rect(x,y,w,rowH), tr("bench.panel"), BTN_PRIMARY))
                    openInstrument(pid);
                y += rowH + 6*s;
            }
            float dh = ui.wrappedText(Rect(x, y, w, 0), partDesc(*p->def), ui.th.textDim, 12.5f * s);
            y += dh + 6 * s;

            heading(tr("insp.heading.properties"));
            label(tr("insp.label.label"));
            std::string lbl = p->label;
            if (ui.textField("lbl" + std::to_string(pid), Rect(x + lw, y, w - lw, rowH - 4 * s), lbl) && lbl != p->label && !lbl.empty()) {
                checkpoint();
                if (PartInst* pp = doc.part(pid)) pp->label = lbl;
                changed();
            }
            y += rowH + 2 * s;
            Props merged = p->effectiveProps();
            PartDefPtr def = p->def;  // keep alive while editing
            for (auto& pd : def->propDefs) {
                if (p->type=="utp1306" && p->prop("panelLock")=="On" && pd.key!="output" && pd.key!="panelLock") continue;
  // A resistor's value, band count, tolerance and temperature coefficient are
         // edited together in the colour code calculator below.
  if (p->type == "resistor" && (pd.key == "resistance" || pd.key == "bands" || pd.key == "tolerance" || pd.key == "tempco")) {
      if (pd.key != "resistance") continue;
      heading(tr("cc.heading"));
      cc::Spec spec = cc::specFromProps(merged);
      if (colorCalcWidget("inspcc" + std::to_string(pid), x, y, w, spec, inspBandSel)) setPartProps(pid, cc::propsFromSpec(spec));
      continue;
         }
                label(propLabel(pd));
                std::string val = merged[pd.key];
                if (ui.comboField("prop" + std::to_string(pid) + pd.key, Rect(x + lw, y, w - lw, rowH - 4 * s), val, selectableOptions(*def, pd), editableProp(pd),
                                  [&pd](const std::string& v) { return optionLabel(pd, v); }))
                    setPartProp(pid, pd.key, val);
                y += rowH + 2 * s;
            }
            p = doc.part(pid);
            if (!p) { ui.endScroll(); return; }

            if (p->def->sim == "board" || p->def->sim == "mcu") {
                heading(tr("insp.heading.program"));
                std::string info;
                if (p->code.empty()) info = tr("insp.msg.program_info");
                else {
                    int lines = 1;
                    for (char ch : p->code) lines += ch == '\n';
                    info = trf("insp.msg.program_lines", {std::to_string(lines)});
                }
                y += ui.wrappedText(Rect(x, y, w, 0), info, ui.th.textDim, 12.5f * s) + 6 * s;
                float bw = p->code.empty() ? w : (w - 8 * s) * 0.62f;
                if (ui.button("prog-edit", Rect(x, y, bw, rowH), tr(p->code.empty() ? "insp.btn.write_program" : "insp.btn.edit_program"), BTN_PRIMARY)) openCode(pid);
                if (!p->code.empty() && ui.button("prog-up", Rect(x + bw + 8 * s, y, w - bw - 8 * s, rowH), tr("insp.btn.upload"), BTN_NORMAL)) openUploadSheet(pid);
                y += rowH + 8 * s;
                p = doc.part(pid);
                if (!p) { ui.endScroll(); return; }
            }

            heading(trf("insp.heading.placement", {viewLabel(view)}));
            if (p->inView(view)) {
                Vec2 pos = p->place[view].pos;
                std::string posLine = trf("insp.msg.placement", {num(pos.x * 0.0254, 1), num(pos.y * 0.0254, 1),
                                                                 std::to_string(p->place[view].rot * 90),
                                                                 p->place[view].flip ? tr("insp.msg.flipped") : std::string()});
                g.text({x, y + 10 * s}, posLine, 12.5f * s, ui.th.text, 0, FONT_MONO);
                y += 26 * s;
                float bw = (w - 12 * s) / 3;
                if (iconLabelButton(ui, g, "rotl", Rect(x, y, bw, rowH), "⟲", tr("insp.btn.rotate_left"), !p->def->isBoard,
                                    tr("insp.btn.rotate_left") + "  Shift+Space"))
                    rotateSelection(-1);
                if (iconLabelButton(ui, g, "rotr", Rect(x + bw + 6 * s, y, bw, rowH), "⟳", tr("insp.btn.rotate_right"), !p->def->isBoard,
                                    tr("insp.btn.rotate_right") + "  Space"))
                    rotateSelection(1);
                if (ui.button("flip", Rect(x + 2 * (bw + 6 * s), y, bw, rowH), tr("insp.btn.flip"), BTN_NORMAL, false, !p->def->isBoard)) flipSelection();
                y += rowH + 6 * s;
            } else {
                y += ui.wrappedText(Rect(x, y, w, 0), trf("insp.msg.not_in_view", {viewLabel(view)}), ui.th.textDim, 12.5f * s) + 6 * s;
            }

            heading(tr("insp.heading.connections"));
            ensureConn();
            int connected = 0;
            for (size_t i = 0; i < p->def->pins.size(); i++) if (conn.pinConnectedInView(view, p->id, (int)i)) connected++;
            g.text({x, y + 10 * s}, trf("insp.msg.pins", {std::to_string(p->def->pins.size()), std::to_string(connected)}), 12.5f * s, ui.th.text, 0);
            y += 26 * s;
            if (!p->def->isBreadboard && p->def->pins.size() <= 40) {
                for (size_t i = 0; i < p->def->pins.size(); i++) {
                    int net = conn.netOf(p->id, (int)i);
                    std::string line = p->pinAddress((int)i) + "  →  " + conn.netName(net);
                    if (simOn && net >= 0 && net < (int)sim.netVoltage.size())
                        line += "  (" + num(sim.netVoltage[(size_t)net], 2) + " V)";
                    g.text({x + 6 * s, y + 9 * s}, line, 12 * s, conn.pinConnectedInView(view, p->id, (int)i) ? ui.th.text : ui.th.textDim, 0, FONT_MONO);
                    y += 19 * s;
                }
            }
            y += 8 * s;
            if (ui.button("delpart", Rect(x, y, w, rowH), tr("insp.btn.delete_part"), BTN_NORMAL)) deleteSelection();
            y += rowH + 12 * s;
        }
    } else if (nsel == 1 && selWires.size() == 1) {
        Wire* wr = doc.wire(*selWires.begin());
        if (wr) {
            int wid = wr->id;
            g.text({x, y + 14 * s}, tr(view == PCB ? "insp.item.trace" : "insp.item.wire"), 16 * s, ui.th.text, 0);
            y += 34 * s;
            float length = 0;
            for (size_t i = 0; i + 1 < wr->pts.size(); i++) length += dist(wr->pts[i], wr->pts[i + 1]);
            size_t bends = wr->pts.size() >= 2 ? wr->pts.size() - 2 : 0;
            ensureConn();
            y += ui.wrappedText(Rect(x, y, w, 0),
                                trf("insp.msg.length", {num(length * 0.0254, 1), wr->freehand ? tr("wire.freehand") : trn("insp.msg.bends", (long long)bends), conn.netName(conn.wireNet(wid))}),
                                ui.th.textDim, 12.5f * s) + 6 * s;
            for (int e = 0; e < 2; e++) {
                const WireEnd& end = wr->ends[e];
                std::string t = tr(e == 0 ? "insp.msg.from" : "insp.msg.to");
                if (end.attached()) {
                    const PartInst* p = doc.part(end.part);
                    t += p ? p->pinAddress(end.pin) : "?";
                } else t += tr("insp.msg.not_attached");
                g.text({x, y + 9 * s}, t, 12.5f * s, end.attached() ? ui.th.text : ui.th.danger, 0, FONT_MONO);
                y += 20 * s;
            }
            if (supportsFreehand(wr->view)) {
                y += 6*s;
                float bw = (w - 6*s) / 2;
                for (bool free : {false, true}) {
                    const char* key = free ? "wire.freehand" : "wire.regular";
                    Rect b(x + (free ? bw+6*s : 0), y, bw, rowH);
                    if (ui.button(key, b, tr(key), BTN_NORMAL, wr->freehand == free) && wr->freehand != free) {
                        Wire next = *wr;
                        if (setWireFreehand(doc, next, free)) {
                            checkpoint();
                            wr = doc.wire(wid);
                            *wr = std::move(next);
                            changed();
                        }
                    }
                }
                y += rowH + 6*s;
            }
            if (wr->view == BB) {
                heading(tr("insp.heading.color"));
                const uint32_t cs[] = {rgba(65, 140, 225), rgba(220, 50, 50), rgba(40, 40, 40), rgba(240, 200, 40), rgba(40, 170, 80),
                                       rgba(245, 140, 30), rgba(240, 240, 240), rgba(150, 150, 150), rgba(140, 70, 190)};
                float sw = 30 * s;
                float cx = x;
                for (int i = 0; i < 9; i++) {
                    if (cx + sw > x + w) { cx = x; y += sw + 6 * s; }
                    Rect b(cx, y, sw, sw);
                    bool cur = wr->color == cs[i];
                    if (ui.button("wcol" + std::to_string(i), b, "", BTN_FLAT)) setWireColor(view, wid, cs[i]);
                    g.fillCircle(b.center(), sw * 0.38f, cs[i]);
                    g.strokeCircle(b.center(), sw * 0.38f, std::max(1.f, s), rgba(0, 0, 0, 60));
                    if (cur) g.strokeCircle(b.center(), sw * 0.48f, 2 * s, ui.th.accent);
                    cx += sw + 6 * s;
                }
                y += sw + 8 * s;
            } else if (wr->view == PCB) {
                heading(tr("insp.heading.layer"));
                float bw = (w - 6 * s) / 2;
                if (ui.button("ltop", Rect(x, y, bw, rowH), tr("insp.layer.top"), BTN_NORMAL, wr->layer == TOP)) { checkpoint(); doc.wire(wid)->layer = TOP; changed(); }
                if (ui.button("lbot", Rect(x + bw + 6 * s, y, bw, rowH), tr("insp.layer.bottom"), BTN_NORMAL, wr->layer == BOTTOM)) { checkpoint(); doc.wire(wid)->layer = BOTTOM; changed(); }
                y += rowH + 6 * s;
                wr = doc.wire(wid);
                heading(tr("insp.heading.width"));
                const float ws[] = {8, 12, 16, 24, 32, 48};
                float cx = x;
                for (float tw : ws) {
                    std::string lbl = std::to_string((int)tw) + " mil";
                    float bwid = g.textWidth(lbl, 12.5f * s) + 18 * s;
                    if (cx + bwid > x + w) { cx = x; y += 32 * s; }
                    if (ui.button("tw" + lbl, Rect(cx, y, bwid, 26 * s), lbl, BTN_CHIP, std::fabs(wr->width - tw) < 0.1f)) {
                        checkpoint();
                        if (Wire* ww = doc.wire(wid)) ww->width = tw;
                        rememberTraceWidth(view, tw);  // new traces keep this width
                        changed();
                    }
                    cx += bwid + 6 * s;
                }
                y += 36 * s;
            }
            if (ui.button("straight", Rect(x, y, w, rowH), tr(wr->freehand ? "insp.btn.remove_bends" : "insp.btn.straighten"), BTN_NORMAL)) {
                checkpoint();
                if (Wire* ww = doc.wire(wid)) {
                    if (ww->freehand) setWireFreehand(doc, *ww, false);
                    else ww->pts = {ww->pts.front(), ww->pts.back()};
                    ww->tidy = false;
                }
                changed();
            }
            y += rowH + 6 * s;
            if (ui.button("delwire", Rect(x, y, w, rowH), tr(view == PCB ? "insp.btn.delete_trace" : "insp.btn.delete_wire"), BTN_NORMAL)) deleteSelection();
            y += rowH + 12 * s;
        }
    } else if (nsel == 1 && selNotes.size() == 1) {
        Note* n = doc.note(*selNotes.begin());
        if (n) {
            int nid = n->id;
            g.text({x, y + 14 * s}, tr("insp.item.note"), 16 * s, ui.th.text, 0);
            y += 34 * s;
            std::string t = n->text;
            if (ui.textField("note" + std::to_string(nid), Rect(x, y, w, rowH), t, tr("insp.msg.note_text"))) {
                checkpoint();
                if (Note* nn = doc.note(nid)) nn->text = t;
                changed();
            }
            y += rowH + 6 * s;
            // text size: world units, so it grows with the drawing like the note box does
            auto bump = [&](float d) {
                checkpoint();
                if (Note* nn = doc.note(nid)) nn->textSize = std::clamp(nn->textSize + d, 32.f, 240.f);
                changed();
            };
            float bw = 46 * s;
            if (ui.button("notefs-", Rect(x, y, bw, rowH), "A-", BTN_NORMAL, false, n->textSize > 33)) bump(-8);
            if (ui.button("notefs+", Rect(x + w - bw, y, bw, rowH), "A+", BTN_NORMAL, false, n->textSize < 239)) bump(8);
            g.text({x + w / 2, y + rowH / 2}, std::to_string((int)std::lround(n->textSize)), 13 * s, ui.th.textDim, 1);
            y += rowH + 6 * s;
            y += ui.wrappedText(Rect(x, y, w, 0), tr("insp.msg.note_tip"), ui.th.textDim, 12 * s) + 6 * s;
            if (ui.button("delnote", Rect(x, y, w, rowH), tr("insp.btn.delete_note"), BTN_NORMAL)) deleteSelection();
            y += rowH + 12 * s;
            if (Note* nn = doc.note(nid)) {
                size_t pos;
                while ((pos = nn->text.find("\\n")) != std::string::npos) nn->text.replace(pos, 2, "\n");
            }
        }
    } else if (nsel == 1 && selAnnos.size() == 1) {
        Anno* a = doc.anno(*selAnnos.begin());
        if (a) {
            int aid = a->id;
            g.text({x, y + 14 * s}, annoKindLabel(a->kind), 16 * s, ui.th.text, 0);
            y += 34 * s;
            if (a->kind == AnnoKind::Text) {
                std::string t = a->text;
                if (ui.textField("annotext" + std::to_string(aid), Rect(x, y, w, rowH), t, tr("anno.text"))) {
                    checkpoint();
                    if (Anno* aa = doc.anno(aid)) {
                        annoSetText(*aa, t);
                        annoFitText(*aa, g);  // a point text grows with its text straight away
                    }
                    changed();
                }
                y += rowH + 6 * s;
                auto bump = [&](float d) {
                    checkpoint();
                    if (Anno* aa = doc.anno(aid)) {
                        annoBumpTextSize(*aa, d);
                        annoFitText(*aa, g);  // the box follows the bigger glyphs
                    }
                    changed();
                };
                float bw = 46 * s;
                if (ui.button("annofs-", Rect(x, y, bw, rowH), "A-", BTN_NORMAL, false, a->textSize > 33)) bump(-8);
                if (ui.button("annofs+", Rect(x + w - bw, y, bw, rowH), "A+", BTN_NORMAL, false, a->textSize < 399)) bump(8);
                g.text({x + w / 2, y + rowH / 2}, std::to_string((int)std::lround(a->textSize)), 13 * s, ui.th.textDim, 1);
                y += rowH + 6 * s;
                // Regular or monospaced face: monospaced suits pin tables, code and aligned columns.
                g.text({x, y + 9 * s}, tr("anno.font"), 12 * s, ui.th.textDim, 0);
                y += 22 * s;
                float fw = (w - 6 * s) / 2;
                const FontFace faces[2] = {FONT_UI, FONT_MONO};
                const char* faceKeys[2] = {"anno.font.regular", "anno.font.mono"};
                for (int k = 0; k < 2; k++) {
                    Rect fb(x + (float)k * (fw + 6 * s), y, fw, rowH);
                    if (ui.button(std::string("annofont") + std::to_string(k), fb, "", BTN_CHIP, a->font == faces[k]) && a->font != faces[k]) {
                        checkpoint();
                        if (Anno* aa = doc.anno(aid)) {
                            aa->font = faces[k];
                            annoFitText(*aa, g);  // a face has its own widths: refit a point text
                        }
                        changed();
                    }
                    if (Anno* aa = doc.anno(aid))  // the label in its own face, so the choice previews itself
                        g.text(fb.center(), tr(faceKeys[k]), 13 * s, aa->font == faces[k] ? ui.th.accentText : ui.th.text, 1, faces[k]);
                }
                y += rowH + 6 * s;
                // Point text hugs its glyphs and never wraps; a text box keeps the frame
                // the user sizes and wraps inside it. Switching to a box keeps the size
                // just measured, switching back re-measures it.
                g.text({x, y + 9 * s}, tr("anno.textmode"), 12 * s, ui.th.textDim, 0);
                y += 22 * s;
                const bool pointNow = a->pointText;
                float mw = (w - 6 * s) / 2;
                const char* modeKeys[2] = {"anno.textmode.point", "anno.textmode.box"};
                for (int k = 0; k < 2; k++) {
                    bool point = k == 0;
                    Rect mb(x + (float)k * (mw + 6 * s), y, mw, rowH);
                    if (ui.button(std::string("annotextmode") + std::to_string(k), mb, tr(modeKeys[k]), BTN_CHIP, point == pointNow) &&
                        point != pointNow) {
                        checkpoint();
                        if (Anno* aa = doc.anno(aid)) {
                            aa->pointText = point;
                            annoFitText(*aa, g);  // to a box: keeps the measured size; to a point: fits again
                        }
                        changed();
                    }
                }
                y += rowH + 6 * s;
            }
            if (a->kind == AnnoKind::Image) {
                // What the picture is: format and pixel size, straight from the store.
                const ImageBlob* blob = doc.image(a->image);
                std::string info = blob ? trf("anno.image_info", {imageFormatLabel(blob->mime), std::to_string(blob->w), std::to_string(blob->h)})
                                        : tr("anno.image_missing");
                y += ui.wrappedText(Rect(x, y, w, 0), info, blob ? ui.th.textDim : ui.th.danger, 12.5f * s) + 8 * s;
                // Rotation: stepped here, snapped while dragging the grip, reset to 0°.
                g.text({x, y + 9 * s}, tr("anno.rotation"), 12 * s, ui.th.textDim, 0);
                y += 22 * s;
                const float rb = 46 * s;
                if (ui.button("animrot-", Rect(x, y, rb, rowH), "−15°", BTN_NORMAL)) setImageRotation(selAnnos, a->rotation - 15.f);
                if (ui.button("animrot0", Rect(x + rb + 6 * s, y, rb, rowH), tr("anno.rotation.reset"), BTN_NORMAL)) setImageRotation(selAnnos, 0.f);
                if (ui.button("animrot+", Rect(x + 2 * (rb + 6 * s), y, rb, rowH), "+15°", BTN_NORMAL)) setImageRotation(selAnnos, a->rotation + 15.f);
                g.text({x + 3 * (rb + 6 * s) + 4 * s, y + rowH / 2}, std::to_string((int)std::lround(a->rotation)) + "°", 13 * s, ui.th.text, 0);
                y += rowH + 6 * s;
                if (blob && blob->w > 0 && blob->h > 0) {
                    // Undo any stretching: back to the picture's own width/height ratio.
                    if (ui.button("animratio", Rect(x, y, w, rowH), tr("anno.ratio_original"), BTN_NORMAL)) {
                        checkpoint();
                        if (Anno* aa = doc.anno(aid)) aa->b.y = std::max(kImageMinSide, aa->b.x * (float)blob->h / (float)blob->w);
                        changed();
                    }
                    y += rowH + 6 * s;
                }
                // Backdrop: solid colour behind the transparent pixels, or none at all.
                g.text({x, y + 9 * s}, tr("anno.backdrop"), 12 * s, ui.th.textDim, 0);
                y += 22 * s;
                const char* bgKeys[5] = {"anno.backdrop.none", "anno.backdrop.white", "anno.backdrop.light",
                                         "anno.backdrop.dark", "anno.backdrop.black"};
                const uint32_t bgCols[5] = {0, rgba(255, 255, 255), rgba(235, 236, 238), rgba(70, 76, 84), rgba(20, 22, 26)};
                float bsw = 30 * s, bx = x;
                for (int k = 0; k < 5; k++) {
                    Rect sb(bx, y, bsw, bsw);
                    bool cur = a->fill == bgCols[k];
                    if (ui.button("animbg" + std::to_string(k), sb, "", BTN_FLAT)) {
                        checkpoint();
                        if (Anno* aa = doc.anno(aid)) aa->fill = bgCols[k];
                        changed();
                    }
                    if (bgCols[k] & 0xFF) {
                        g.fillRect(sb.inset(4 * s), bgCols[k]);
                    } else {  // "none": a crossed-out swatch
                        g.fillRect(sb.inset(4 * s), rgba(255, 255, 255));
                        g.dashedLine(sb.center() - Vec2(9 * s, 9 * s), sb.center() + Vec2(9 * s, 9 * s), std::max(1.f, s), 4 * s, 3 * s, rgba(200, 60, 60));
                    }
                    g.strokeRect(sb, std::max(1.f, s), cur ? ui.th.accent : ui.th.border);
                    ui.tooltip(sb, tr(bgKeys[k]));
                    bx += bsw + 6 * s;
                }
                y += bsw + 10 * s;
                bool framed = a->framed;
                if (ui.checkbox("animframe" + std::to_string(aid), Rect(x, y, w, rowH), tr("anno.framed"), framed)) {
                    checkpoint();
                    if (Anno* aa = doc.anno(aid)) aa->framed = framed;
                    changed();
                }
                y += rowH + 6 * s;
                if (a->framed) {
                    g.text({x, y + 9 * s}, tr("anno.border"), 12 * s, ui.th.textDim, 0);
                    y += 22 * s;
                    const bool solid = !a->dashed;
                    float hw = (w - 6 * s) / 2;
                    if (ui.button("animstyle-solid", Rect(x, y, hw, rowH), tr("anno.border.solid"), BTN_CHIP, solid) && solid == false) {
                        checkpoint();
                        if (Anno* aa = doc.anno(aid)) aa->dashed = false;
                        changed();
                    }
                    if (ui.button("animstyle-dash", Rect(x + hw + 6 * s, y, hw, rowH), tr("anno.border.dashed"), BTN_CHIP, !solid) && solid) {
                        checkpoint();
                        if (Anno* aa = doc.anno(aid)) aa->dashed = true;
                        changed();
                    }
                    y += rowH + 6 * s;
                }
            }
            auto heading2 = [&](const std::string& t) {
                y += 8 * s;
                g.text({x, y + 9 * s}, t, 12 * s, ui.th.textDim, 0);
                y += 22 * s;
            };
            heading2(tr("anno.stroke_color"));
            float sw = 30 * s;
            float cx = x;
            const std::vector<uint32_t>& pal = annoPalette();
            for (size_t i = 0; i < pal.size(); i++) {
                if (cx + sw > x + w) { cx = x; y += sw + 6 * s; }
                Rect b(cx, y, sw, sw);
                bool cur = a->stroke == pal[i];
                if (ui.button("ancol" + std::to_string(i), b, "", BTN_FLAT)) {
                    checkpoint();
                    if (Anno* aa = doc.anno(aid)) aa->stroke = pal[i];
                    changed();
                }
                g.fillCircle(b.center(), sw * 0.38f, pal[i]);
                g.strokeCircle(b.center(), sw * 0.38f, std::max(1.f, s), rgba(0, 0, 0, 60));
                if (cur) g.strokeCircle(b.center(), sw * 0.48f, 2 * s, ui.th.accent);
                cx += sw + 6 * s;
            }
            y += sw + 10 * s;
            // Stroke width: four steps, drawn to scale so the choice previews itself.
            // A picture uses them for its frame, which only exists when it is framed.
            const bool shape = a->kind == AnnoKind::Rect || a->kind == AnnoKind::Line || a->kind == AnnoKind::Circle;
            const bool bordered = shape || (a->kind == AnnoKind::Image && a->framed);
            if (bordered) {
                heading2(tr("anno.width"));
                const char* widthKeys[4] = {"anno.width.thin", "anno.width.medium", "anno.width.thick", "anno.width.heavy"};
                float cw = x;
                for (int k = 0; k < 4; k++) {
                    std::string lbl = tr(widthKeys[k]);
                    float bw = std::max(46 * s, g.textWidth(lbl, 12.5f * s) + 18 * s);
                    if (cw + bw > x + w) { cw = x; y += 32 * s; }
                    Rect wb(cw, y, bw, 26 * s);
                    if (ui.button("anow" + std::to_string(k), wb, "", BTN_CHIP, a->widthStep == k) && a->widthStep != k) {
                        checkpoint();
                        if (Anno* aa = doc.anno(aid)) aa->widthStep = k;
                        changed();
                    }
                    Anno sample = *a;
                    sample.widthStep = k;
                    float lw = annoStrokePx(sample, s);
                    uint32_t tc = a->widthStep == k ? ui.th.accentText : ui.th.text;
                    g.text({wb.center().x, wb.center().y - 6 * s}, lbl, 11.5f * s, tc, 1);
                    g.line({wb.x + 6 * s, wb.b() - 4 * s}, {wb.r() - 6 * s, wb.b() - 4 * s}, std::max(1.f, lw),
                           a->widthStep == k ? ui.th.accentText : ui.th.textDim);
                    cw += bw + 6 * s;
                }
                y += 34 * s;
            }
            // Text has no outline, so a dashed stroke would change nothing: shapes only.
            // A picture's dash style is its frame's, offered above as two chips.
            if (a->kind != AnnoKind::Text && a->kind != AnnoKind::Image) {
                bool dashed = a->dashed;
                if (ui.checkbox("annodash" + std::to_string(aid), Rect(x, y, w, rowH), tr("anno.dashed"), dashed)) {
                    checkpoint();
                    if (Anno* aa = doc.anno(aid)) aa->dashed = dashed;
                    changed();
                }
                y += rowH + 6 * s;
                if (view == PCB) y += ui.wrappedText(Rect(x, y, w, 0), tr("anno.pcb_dashed"), ui.th.textDim, 12 * s) + 6 * s;
            }
            if (ui.button("delanno", Rect(x, y, w, rowH), tr("insp.btn.delete_anno"), BTN_NORMAL)) deleteSelection();
            y += rowH + 12 * s;
        }
    } else if (nsel > 1) {
        g.text({x, y + 14 * s}, trn("insp.msg.items_selected", (long long)nsel), 16 * s, ui.th.text, 0);
        y += 40 * s;
        float bw = (w - 12 * s) / 3;
        if (iconLabelButton(ui, g, "mrotl", Rect(x, y, bw, rowH), "⟲", tr("insp.btn.rotate_left"), true,
                            tr("insp.btn.rotate_left") + "  Shift+Space"))
            rotateSelection(-1);
        if (iconLabelButton(ui, g, "mrotr", Rect(x + bw + 6 * s, y, bw, rowH), "⟳", tr("insp.btn.rotate_right"), true,
                            tr("insp.btn.rotate_right") + "  Space"))
            rotateSelection(1);
        if (ui.button("mflip", Rect(x + 2 * (bw + 6 * s), y, bw, rowH), tr("insp.btn.flip"))) flipSelection();
        y += rowH + 6 * s;
        if (ui.button("mdup", Rect(x, y, w, rowH), tr("insp.btn.duplicate"))) duplicate();
        y += rowH + 6 * s;
        if (ui.button("mdel", Rect(x, y, w, rowH), tr("insp.btn.delete_selection"))) deleteSelection();
        y += rowH + 12 * s;
    } else {
        heading(tr("insp.heading.project"));
        label(tr("insp.label.title"));
        std::string t = doc.title;
        if (ui.textField("ptitle", Rect(x + lw, y, w - lw, rowH - 4 * s), t) && t != doc.title) { checkpoint(); doc.title = t; changed(); }
        y += rowH + 2 * s;
        label(tr("insp.label.author"));
        std::string a = doc.author;
        if (ui.textField("pauthor", Rect(x + lw, y, w - lw, rowH - 4 * s), a, tr("insp.msg.author_placeholder")) && a != doc.author) { checkpoint(); doc.author = a; changed(); }
        y += rowH + 2 * s;
        label(tr("insp.label.notes"));
        std::string nt = doc.notesText;
        if (ui.textField("pnotes", Rect(x + lw, y, w - lw, rowH - 4 * s), nt, tr("insp.msg.notes_placeholder")) && nt != doc.notesText) { checkpoint(); doc.notesText = nt; changed(); }
        y += rowH + 2 * s;
        if (!doc.notesText.empty()) y += ui.wrappedText(Rect(x, y, w, 0), doc.notesText, ui.th.textDim, 12.5f * s) + 4 * s;

        ensureConn();
        heading(tr("insp.heading.status"));
        RoutingStatus st;
        conn.ratsnest(doc, view, &st);
        int nparts = 0, nwires = 0;
        for (auto& p : doc.parts) if (p.inView(view)) nparts++;
        for (auto& wr : doc.wires) if (wr.view == view) nwires++;
        g.text({x, y + 9 * s}, trf(view == PCB ? "insp.msg.parts_traces" : "insp.msg.parts_wires", {std::to_string(nparts), std::to_string(nwires)}),
               12.5f * s, ui.th.text, 0);
        y += 20 * s;
        std::string routeLine;
        if (st.connectionsToRoute == 0) routeLine = st.nets ? trf("insp.msg.routing_done", {std::to_string(st.nets)}) : tr("insp.msg.no_connections");
        else routeLine = trf("insp.msg.routing_todo", {std::to_string(st.routedNets), std::to_string(st.nets), std::to_string(st.connectionsToRoute)});
        y += ui.wrappedText(Rect(x, y, w, 0), routeLine, st.connectionsToRoute ? ui.th.danger : ui.th.ok, 12.5f * s) + 2 * s;
        std::string fileLine = filePath.empty() ? tr("insp.msg.not_saved") : filePath;
        y += ui.wrappedText(Rect(x, y, w, 0), fileLine + (dirty() ? tr("insp.msg.unsaved") : std::string()), ui.th.textDim, 12 * s) + 4 * s;

        if (view == PCB) {
            heading(tr("insp.heading.rules"));
            label(tr("insp.label.trace_width"));
            std::string tw = std::to_string((int)doc.rules.traceWidth);
            if (ui.comboField("rtw", Rect(x + lw, y, w - lw, rowH - 4 * s), tw, {"8", "12", "16", "24", "32", "48"}, true)) {
                checkpoint();
                doc.rules.traceWidth = std::clamp((float)std::atof(tw.c_str()), 4.f, 200.f);
                changed();
            }
            y += rowH + 2 * s;
            label(tr("insp.label.clearance"));
            std::string cl = std::to_string((int)doc.rules.clearance);
            if (ui.comboField("rcl", Rect(x + lw, y, w - lw, rowH - 4 * s), cl, {"6", "8", "10", "12", "16", "20"}, true)) {
                checkpoint();
                doc.rules.clearance = std::clamp((float)std::atof(cl.c_str()), 2.f, 100.f);
                changed();
            }
            y += rowH + 2 * s;
            y += ui.wrappedText(Rect(x, y, w, 0), tr("insp.msg.values_mils"), ui.th.textDim, 12 * s) + 4 * s;
        }
        heading(tr("insp.heading.tips"));
        const std::string& tips = tr(view == BB ? "tips.breadboard" : view == SCH ? "tips.schematic" : "tips.pcb");
        y += ui.wrappedText(Rect(x, y, w, 0), tips, ui.th.textDim, 12.5f * s) + 8 * s;
    }
    lastH = y - (area.y + oy) + 20 * s;
    ui.endScroll();
}

// ---------------------------------------------------------------------------
// Selection mode bar: while a modifier (or a selection of one class) is active it
// names the mode and offers the quick actions of that class, with their shortcuts.
// ---------------------------------------------------------------------------

void App::drawSelectionBar() {
    selBarRect = Rect();
    if (readOnly || startScreen || embedMode || ui.blocking()) return;
    float s = ui.s;
    auto& th = ui.th;
    int objects = (int)(selParts.size() + selWires.size() + selNotes.size() + selAnnos.size());
    int pins = (int)selPins.size();
    int mode = 0;
    if (pins > 0) mode = 2;
    else if (objects > 0) mode = 1;
    else mode = selectionModifierMode();  // modifier held, nothing selected yet
    if (mode == 0) return;

    struct Act {
        std::string id, label, key;
        std::function<void()> fn;
        bool enabled = true;
    };
    std::vector<Act> acts;
    if (mode == 1) {
        int parts = 0, grouped = 0;
        for (int id : selParts) {
            const PartInst* p = doc.part(id);
            if (!p || !p->def || p->def->isBoard || p->def->isBreadboard) continue;
            parts++;
            if (p->group > 0) grouped++;
        }
        acts.push_back({"selbar-del", tr("selbar.delete"), "Del", [this]() { deleteSelection(); }, objects > 0});
        acts.push_back({"selbar-grp", tr("selbar.group"), "Ctrl+G", [this]() { groupSelectedParts(); }, parts >= 2});
        acts.push_back({"selbar-ungrp", tr("selbar.ungroup"), "Ctrl+Shift+G", [this]() { ungroupSelectedParts(); }, grouped > 0});
    } else {
        bool anyNames = false;
        for (auto& pr : selPins)
            if (!doc.netLabel(pr.part, pr.pin).empty()) { anyNames = true; break; }
        acts.push_back({"selbar-net", tr("selbar.new_net"), "N", [this]() { startNetFromPins(); }, pins > 0});
        acts.push_back({"selbar-join", tr("selbar.join_net"), "J", [this]() { openJoinNetMenu(); }, pins > 0});
        acts.push_back({"selbar-clear", tr("selbar.clear_names"), "Del", [this]() { clearPinNames(); }, anyNames});
    }

    std::string title = tr(mode == 1 ? "selbar.objects" : "selbar.pins");
    int count = mode == 1 ? objects : pins;
    std::string countText = count > 0 ? trf("selbar.count", {std::to_string(count)}) : std::string();
    std::string hint = count > 0 ? std::string() : tr(mode == 1 ? "selbar.hint_objects" : "selbar.hint_pins");
    float px = 13 * s, kx = 10.5f * s, titlePx = 13.5f * s;
    float avail = std::max(200 * s, rCanvas.w - 20 * s);
    bool showKeys = true;
    // Narrow screens: shrink the text, then drop the shortcut chips (they stay in the
    // tooltip); the actions themselves must never fall off the bar.
    auto measure = [&](float sc, bool keys) {
        float w = 24 * s + g.textWidth(title, titlePx * sc);
        if (!countText.empty()) w += 10 * s + g.textWidth(countText, 11.5f * s * sc);
        if (!hint.empty()) w += 12 * s + g.textWidth(hint, 11.5f * s * sc);
        for (auto& a : acts)
            w += 30 * s + g.textWidth(a.label, px * sc) + (keys ? g.textWidth(a.key, kx * sc) + 8 * s : 0);
        return w + 10 * s;
    };
    float sc = 1.f;
    float width = measure(sc, true);
    while (width > avail && sc > 0.7001f) {
        sc -= 0.1f;
        width = measure(sc, true);
    }
    if (width > avail) {
        showKeys = false;
        sc = 1.f;
        width = measure(sc, false);
        while (width > avail && sc > 0.7001f) {
            sc -= 0.1f;
            width = measure(sc, false);
        }
    }
    width = std::min(width, avail);
    px *= sc;
    kx *= sc;
    titlePx *= sc;
    float height = 38 * s;
    Rect bar(rCanvas.center().x - width / 2, rCanvas.b() - height - 8 * s, width, height);
    selBarRect = bar;
    g.fillRoundRect(Rect(bar.x + 2 * s, bar.y + 3 * s, bar.w, bar.h), 19 * s, rgba(0, 0, 0, 26));
    g.fillRoundRect(bar, 19 * s, rgba(26, 30, 40, 238));
    g.strokeRoundRect(bar, 19 * s, std::max(1.f, s), withAlpha(th.accent, 180));
    float x = bar.x + 12 * s;
    g.text({x, bar.center().y}, title, titlePx, rgba(255, 255, 255), 0);
    x += g.textWidth(title, titlePx) + 8 * s;
    if (!countText.empty()) {
        g.text({x, bar.center().y}, countText, 11.5f * s * sc, withAlpha(rgba(255, 255, 255), 160), 0);
        x += g.textWidth(countText, 11.5f * s * sc) + 8 * s;
    }
    if (!hint.empty()) {
        g.text({x, bar.center().y}, g.ellipsize(hint, 11.5f * s * sc, bar.r() - x - 12 * s), 11.5f * s * sc,
               withAlpha(rgba(255, 255, 255), 150), 0);
        return;
    }
    for (auto& a : acts) {
        float lw = g.textWidth(a.label, px), kw = g.textWidth(a.key, kx);
        float aw = lw + 30 * s + (showKeys ? kw + 8 * s : 0);
        if (x + aw > bar.r() - 8 * s) aw = std::max(0.f, bar.r() - 8 * s - x);
        Rect b(x, bar.y + 5 * s, aw, bar.h - 10 * s);
        // Flat buttons on the dark bar, so the white label and the shortcut stay legible.
        bool clicked = ui.button(a.id, b, "", BTN_FLAT, false, a.enabled);
        if (ui.hovered(b) && a.enabled) g.fillRoundRect(b, 5 * s, withAlpha(rgba(255, 255, 255), 26));
        uint32_t col = a.enabled ? rgba(255, 255, 255) : withAlpha(rgba(255, 255, 255), 80);
        g.text({b.x + 8 * s, b.center().y}, g.ellipsize(a.label, px, b.w - 16 * s), px, col, 0);
        if (showKeys)
            g.text({b.r() - 8 * s, b.center().y}, a.key, kx, withAlpha(rgba(255, 255, 255), a.enabled ? 150 : 70), 2);
        else
            ui.tooltip(b, a.label + "  " + a.key);
        if (clicked && a.enabled) a.fn();
        x += aw + 6 * s;
    }
}

// ---------------------------------------------------------------------------
// Bottom toolbar
// ---------------------------------------------------------------------------

void App::drawToolbar() {
    float s = ui.s;
    Rect r = rBottom;
    g.fillRect(Rect(0, r.y, (float)winW, (float)winH - r.y), ui.th.panel2);
    g.fillRect({0, r.y, (float)winW, std::max(1.f, s)}, ui.th.border);
    struct Tool { std::string id, icon, label; std::function<void()> fn; bool sel; bool enabled; std::string tip; };
    std::vector<Tool> tools;
    bool anySel = !selParts.empty() || !selWires.empty() || !selNotes.empty() || !selAnnos.empty();
    if (compact) {
        tools.push_back({"t-parts", "parts", tr("tb.parts"), [this]() { drawerParts = !drawerParts; drawerInspector = drawerLayers = drawerNets = false; }, drawerParts, true, tr("tip.parts_bin")});
        tools.push_back({"t-layers", "layer", tr("tb.layers"), [this]() { drawerLayers = !drawerLayers; drawerInspector = drawerParts = drawerAI = drawerNets = false; }, drawerLayers, true, tr("tip.layers")});
        tools.push_back({"t-nets", "nets", tr("tb.nets"), [this]() { drawerNets = !drawerNets; drawerInspector = drawerParts = drawerLayers = drawerAI = false; }, drawerNets, true, tr("tip.nets")});
        if (agentsSupported())
            tools.push_back({"t-ai", "bolt", tr("tb.ai"), [this]() { drawerAI = !drawerAI; drawerInspector = drawerParts = drawerLayers = drawerNets = false; }, drawerAI, true, tr("tip.ai")});
        tools.push_back({"t-insp", "inspector", tr("tb.inspect"), [this]() { drawerInspector = !drawerInspector; drawerParts = drawerLayers = drawerAI = drawerNets = false; }, drawerInspector, true, tr("tip.inspector")});
    }
    // Drawing tools: one button per tool, the active one highlighted. Esc (or the
    // select button) leaves the tool and returns to plain selection.
    tools.push_back({"t-sel", "select", tr("tb.select"), [this]() { clickRouting = false; setTool(TOOL_SELECT); }, tool == TOOL_SELECT && !clickRouting,
                     true, tr("tip.tool_select")});
    tools.push_back({"t-rect", "rect", tr("tb.rect"), [this]() { setTool(TOOL_RECT); }, tool == TOOL_RECT, true, tr("tip.tool_rect")});
    tools.push_back({"t-line", "line", tr("tb.line"), [this]() { setTool(TOOL_LINE); }, tool == TOOL_LINE, true, tr("tip.tool_line")});
    tools.push_back({"t-circ", "circle", tr("tb.circle"), [this]() { setTool(TOOL_CIRCLE); }, tool == TOOL_CIRCLE, true, tr("tip.tool_circle")});
    tools.push_back({"t-text", "text", tr("tb.text"), [this]() { setTool(TOOL_TEXT); }, tool == TOOL_TEXT, true, tr("tip.tool_text")});
    tools.push_back({"t-img", "image", tr("tb.image"), [this]() { insertImageDialog(); }, false, true, tr("tip.add_image")});
    if (!compact || view != PCB) tools.push_back({"t-note", "note", tr("tb.note"), [this]() { addNote(); }, false, true, tr("tip.add_note")});
    tools.push_back({"t-rot", "rotate", tr("tb.rotate"), [this]() { rotateSelection(1); }, false, !selParts.empty(), trf("tip.rotate", {rotationHint(binds)})});
    if (!compact) tools.push_back({"t-flip", "flip", tr("tb.flip"), [this]() { flipSelection(); }, false, !selParts.empty(), tr("tip.flip")});
    tools.push_back({"t-del", "delete", tr("tb.delete"), [this]() { deleteSelection(); }, false, anySel, tr("tip.delete")});
    if (view == PCB) {
        tools.push_back({"t-layer", "layer", tr(activeLayer == TOP ? "tb.top" : "tb.bottom"), [this]() { activeLayer = 1 - activeLayer; }, false, true,
                         tr("tip.active_layer")});
        tools.push_back({"t-route", "route", tr("tb.autoroute"), [this]() { runAutoroute(); }, false, true, tr("tip.autoroute")});
        tools.push_back({"t-drc", "drc", tr("tb.drc"), [this]() { runDrc(); }, false, true, tr("tip.drc")});
    } else {
        tools.push_back({"t-sim", simOn ? "stop" : "play", tr(simOn ? "tb.stop" : "tb.simulate"), [this]() { toggleSim(); }, simOn, true, tr("tip.simulate")});
        // Powered wiring, breadboard auto-wiring and the return-path overlay. On narrow
        // screens the row cannot fit more labelled buttons, so they live in Tools ▸
        // Simulation / Routing there (and the Nets panel has the overlay switch).
        if (!compact) {
            tools.push_back({"t-live", "bolt", tr(liveWiring ? "tb.live_on" : "tb.live"), [this]() { toggleLiveWiring(); }, liveWiring, true, tr("tip.live")});
            if (view == BB)
                tools.push_back({"t-bbroute", "route", tr("tb.autowire"), [this]() { runBreadboardAutoroute(); }, false, !readOnly,
                                 tr("tip.autowire")});
            tools.push_back({"t-flow", "flow", tr(returnPathOn ? "tb.flow_on" : "tb.flow"), [this]() { toggleReturnPath(); },
                             returnPathOn, true, tr("tip.flow")});
        }
    }
    tools.push_back({"t-share", "share", tr(compact ? "tb.share" : "tb.export"), [this]() {}, false, true, tr("tip.share")});

    // More tools in a view (breadboard wiring, live simulation, return path) must not
    // push the zoom controls off the bar: shrink the buttons when the row gets tight.
    const bool twoRows = compact && r.h > 80*s;
    const int columns = (int)(tools.size() + (twoRows ? 1 : 0))/(twoRows ? 2 : 1);
    float available = r.w - (compact ? 8 : 236)*s;
    float bw = std::min(70*s,available/columns);
    float bh = r.h/(twoRows ? 2 : 1)-8*s;
    float start = compact ? r.center().x-bw*columns/2 : r.x+10*s;
    float x = start;
    int index = 0;
    for (auto& t : tools) {
        if (index==columns) x = start;
        float top = r.y + 4*s + (index>=columns ? r.h/2 : 0);
        if (!compact && (t.id=="t-rot" || t.id=="t-sim" || t.id=="t-layer" || t.id=="t-share"))
            g.fillRect({x,top+10*s,std::max(1.f,s),bh-20*s},ui.th.border);
        Rect b(x+2*s,top,bw-4*s,bh);
        ++index;
        auto caption = (twoRows || bw<42*s) ? std::string() : t.label;
        if (ui.iconButton(t.id, b, t.icon, caption, t.sel, t.enabled, t.tip)) {
            if (t.id == "t-share") {
                std::vector<MenuItem> m = {
                    item(tr("tb.share.save_project"), [this]() { saveAs(); }),
                    MenuItem::sep(),
                    item(tr("export.gerber"), [this]() { exportFile("gerber"); }, "", doc.multiView),
                    item(tr("export.svg"), [this]() { exportFile("svg"); }),
                    item(tr("export.png"), [this]() { exportFile("png"); }),
                    item(tr("export.bom"), [this]() { exportFile("bom"); }),
                    item(tr("export.netlist"), [this]() { exportFile("netlist"); }),
                    item(tr("export.spice"), [this]() { exportFile("spice"); }),
                };
                ui.openMenu(b, m, true);
            } else if (t.fn) t.fn();
        }
        x += bw;
    }
    if (!compact) {
        // zoom controls on the right
        float zx = r.r() - 10 * s;
        float h = 34 * s, y = r.center().y - h / 2;
        Rect fit(zx - h, y, h, h);
        if (ui.iconButton("z-fit", fit, "fit", "", false, true, tr("tip.fit"))) fitView(view, rCanvas);
        Rect zin(fit.x - h - 2 * s, y, h, h);
        if (ui.iconButton("z-in", zin, "zoomin", "", false, true, tr("tip.zoom_in"))) zoomAt(1.25f, rCanvas.center());
        char buf[32];
        snprintf(buf, sizeof buf, "%d%%", (int)std::lround(cam[view].zoom / 0.1f * 100));
        float tw = 56 * s;
        g.text({zin.x - tw / 2 - 2 * s, r.center().y}, buf, 13 * s, ui.th.textDim, 1, FONT_MONO);
        Rect zout(zin.x - tw - h - 4 * s, y, h, h);
        if (ui.iconButton("z-out", zout, "zoomout", "", false, true, tr("tip.zoom_out"))) zoomAt(0.8f, rCanvas.center());
        Rect turn(zout.x-h-4*s,y,h,h);
        if (ui.iconButton("z-turn",turn,"turn-left","",false,true,tr("tip.rotate_view"))) rotateViewLeft();
        g.fillRect({turn.x-6*s,y+6*s,std::max(1.f,s),h-12*s},ui.th.border);
        // routing status in the middle
        ensureConn();
        RoutingStatus st;
        conn.ratsnest(doc, view, &st);
        std::string msg;
        uint32_t col = ui.th.textDim;
        if (st.nets == 0) msg = "";
        else if (st.connectionsToRoute == 0) { msg = tr("insp.msg.routing_done"); col = ui.th.ok; }
        else {
            // Same sentence as the inspector status line: one key, one translation.
            msg = trf("insp.msg.routing_todo", {std::to_string(st.routedNets), std::to_string(st.nets), std::to_string(st.connectionsToRoute)});
            col = ui.th.danger;
        }
        if (drawFreehand && supportsFreehand(view)) { msg = tr("wire.freehand") + std::string(" / Esc"); col = ui.th.accent; }
        float left = x + 10 * s, right = turn.x - 12 * s;
        if (!msg.empty() && right - left > 120 * s) {
            msg = g.ellipsize(msg,13*s,right-left);
            g.text({(left + right) / 2, r.center().y}, msg, 13 * s, col, 1);
        }
    }
}

// ---------------------------------------------------------------------------
// Canvas overlays (status pills, hints)
// ---------------------------------------------------------------------------

void App::drawCanvasOverlay() {
    float s = ui.s;
    Rect c = rCanvas;
    bool empty = true;
    for (auto& p : doc.parts) if (p.inView(view) && !p.def->isBoard && !p.def->isBreadboard) { empty = false; break; }
    if (empty && !readOnly && !clickRouting) {
        std::string hint = tr(compact ? "overlay.hint_tap" : "overlay.hint_drag");
        float w = g.textWidth(hint, 15 * s) + 36 * s;
        Rect r(c.center().x - w / 2, c.y + 18 * s, w, 38 * s);
        g.fillRoundRect(r, 19 * s, rgba(255, 255, 255, 230));
        g.strokeRoundRect(r, 19 * s, std::max(1.f, s), ui.th.border);
        g.text(r.center(), hint, 15 * s, ui.th.textDim, 1);
    }
    drawToolHint();
    drawSpecBadge();
    float y = c.y + 12 * s;
    simNotesRect = Rect();
    if (simOn) {
        std::string msg = sim.message.empty() ? tr("overlay.simulating") : sim.message;
        if (vepClock) msg = trf("vep.overlay", {std::to_string(vep.tick)});
        float w = g.textWidth(msg, 13.5f * s) + 44 * s;
        Rect r(c.x + 12 * s, y, w, 30 * s);
        g.fillRoundRect(r, 15 * s, rgba(28, 116, 222, 235));
        g.fillCircle({r.x + 16 * s, r.center().y}, 5 * s, (SDL_GetTicks() / 500) % 2 ? rgba(255, 255, 255) : rgba(160, 200, 255));
        g.text({r.x + 28 * s, r.center().y}, msg, 13.5f * s, rgba(255, 255, 255), 0);
        y += 36 * s;
        // real problems in red; informational notes are folded into one grey line
        std::vector<std::string>& problems = sim.warnings;
        std::vector<std::string>& notes = sim.notes;
        auto box = [&](const std::string& wmsg, uint32_t bg, uint32_t fg) {
            auto lines = wrapText(g, wmsg, 13 * s, std::min(520 * s, c.w - 60 * s));
            float h = 12 * s + (float)lines.size() * 17 * s;
            float ww = 0;
            for (auto& l : lines) ww = std::max(ww, g.textWidth(l, 13 * s));
            Rect r2(c.x + 12 * s, y, ww + 24 * s, h);
            g.fillRoundRect(r2, 8 * s, bg);
            for (size_t i = 0; i < lines.size(); i++) g.text({r2.x + 12 * s, r2.y + 6 * s + 17 * s * ((float)i + 0.5f)}, lines[i], 13 * s, fg, 0);
            y += h + 6 * s;
        };
        for (auto& wmsg : problems) {
            box(wmsg, rgba(200, 50, 50, 235), rgba(255, 255, 255));
            if (y > c.b() - 80 * s) break;
        }
        if (!notes.empty() && y < c.b() - 80 * s) {
            std::string head = trf("overlay.notes", {trn("common.note_count", (long long)notes.size()), simNotesOpen ? "\u25B4" : "\u25BE"});
            float w = g.textWidth(head, 12.5f * s) + 24 * s;
            Rect r(c.x + 12 * s, y, w, 26 * s);
            simNotesRect = r;
            g.fillRoundRect(r, 13 * s, ui.hovered(r) ? rgba(90, 96, 108, 225) : rgba(110, 116, 128, 200));
            g.text({r.x + 12 * s, r.center().y}, head, 12.5f * s, rgba(255, 255, 255), 0);
            if (ui.hovered(r) && ui.in->pressed) {
                simNotesOpen = !simNotesOpen;
                ui.in->pressed = false;
            }
            y += 32 * s;
            if (simNotesOpen)
                for (auto& n : notes) {
                    box(n, rgba(245, 246, 248, 240), rgba(70, 76, 88));
                    if (y > c.b() - 80 * s) break;
                }
        }
    }
    // Return-path analysis: what flows where, and which branch carries the most.
    if (returnPathOn) drawReturnPathLegend(c, y);
    // Powered wiring: editing a live circuit is a deliberate mode, so it says so.
    if (liveWiring) {
        float pulse = (float)((SDL_GetTicks() / 450) % 2);
        std::string msg = tr("overlay.live");
        float w = g.textWidth(msg, 13 * s) + 34 * s;
        Rect r(c.r() - w - 12 * s, c.y + 12 * s, w, 28 * s);
        g.fillRoundRect(r, 14 * s, rgba(210, 120, 20, (int)(225 + 20 * pulse)));
        g.fillCircle({r.x + 15 * s, r.center().y}, 4.5f * s, rgba(255, 245, 200));
        g.text({r.x + 26 * s, r.center().y}, msg, 12.5f * s, rgba(255, 255, 255), 0);
    }
    // Pins are being collected for a new net: the canvas is in "pick" mode.
    if (netPickMode && !readOnly) {
        std::string msg = trf("overlay.net_pick", {std::to_string(netPick.size())});
        float w = g.textWidth(msg, 13 * s) + 28 * s;
        Rect r(c.x + 12 * s, c.b() - 40 * s, w, 29 * s);
        g.fillRoundRect(r, 14 * s, rgba(70, 96, 160, 235));
        g.text(r.center(), msg, 12.5f * s, rgba(255, 255, 255), 1);
    }
    if (view == PCB && !readOnly) {
        std::string lt = trf("overlay.active_layer", {tr(activeLayer == TOP ? "insp.layer.top" : "insp.layer.bottom")});
        float w = g.textWidth(lt, 12.5f * s) + 24 * s;
        Rect r(c.r() - w - 12 * s, c.y + 12 * s, w, 26 * s);
        g.fillRoundRect(r, 13 * s, rgba(0, 0, 0, 120));
        g.text(r.center(), lt, 12.5f * s, activeLayer == TOP ? rgba(255, 200, 120) : rgba(240, 220, 120), 1);
    }
    if (compact) {
        ensureConn();
        RoutingStatus st;
        conn.ratsnest(doc, view, &st);
        if (st.connectionsToRoute > 0 && !readOnly) {
            std::string m = trf("overlay.to_route", {std::to_string(st.connectionsToRoute)});
            float w = g.textWidth(m, 12.5f * s) + 24 * s;
            Rect r(c.x + 10 * s, c.b() - 38 * s, w, 28 * s);
            g.fillRoundRect(r, 14 * s, rgba(200, 50, 50, 220));
            g.text(r.center(), m, 12.5f * s, rgba(255, 255, 255), 1);
        }
        Rect fit(c.r() - 50 * s, c.b() - 50 * s, 40 * s, 40 * s);
        if (!(drawerParts || drawerInspector || drawerLayers || drawerAI || drawerNets) && !embedMode) {
            g.fillRoundRect(fit, 20 * s, rgba(255, 255, 255, 235));
            g.strokeRoundRect(fit, 20 * s, std::max(1.f, s), ui.th.border);
            Rect turn(fit.x-46*s,fit.y,fit.w,fit.h);
            g.fillRoundRect(turn,20*s,rgba(255,255,255,235));
            g.strokeRoundRect(turn,20*s,std::max(1.f,s),ui.th.border);
            if (ui.iconButton("cturn",turn.inset(3*s),"turn-left","",false,true,tr("tip.rotate_view"))) rotateViewLeft();
            if (ui.iconButton("cfit",fit.inset(3*s),"fit","",false,true,tr("tip.fit"))) fitView(view,rCanvas);
        }
    }
    drawSelectionBar();
    drawInlineAnnoEditor();
}
