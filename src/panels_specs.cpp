// ProtoVirtuo — project requirements, independent of the desktop agent.
#include "app.h"
#include "i18n.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {
struct SpecForm {
    std::string signal, check = "frequency", low = "1", high = "3", note;
    std::vector<std::string> signals;
    std::string previewKey;
    SpecResult preview;
    int revision = -1;
    std::string epoch;
    StressResult sweep;
    std::function<bool()> advance;
};

bool parseLimit(const std::string& text, double& out) {
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return end != text.c_str() && !*end && std::isfinite(out) && std::abs(out) <= 1e6;
}

void waveform(Gfx& g, Rect r, const SpecResult& result, uint32_t color) {
    if (result.shape.size() < 2) return;
    std::vector<Vec2> points;
    for (size_t i = 0; i < result.shape.size(); ++i)
        points.push_back({r.x + r.w * i / (result.shape.size() - 1), r.b() - result.shape[i] * r.h});
    g.polyline(points, 2, color, false);
}

std::string reading(const Spec& spec, const SpecResult& result) {
    if (result.error) return result.measured;
    if (spec.check == "frequency" && result.value == 0) return tr("spec.steady");
    return result.measured;
}

static std::string checkLabel(const std::string& check) {
    if (check == "frequency") return tr("spec.frequency");
    if (check == "duty") return tr("spec.duty");
    if (check == "mean") return tr("spec.mean");
    if (check == "range") return tr("spec.range");
    if (check == "swing") return tr("spec.swing");
    if (check == "no_damage") return tr("spec.no_damage");
    return check;
}

std::string requirement(const Spec& spec) {
    auto check = checkLabel(spec.check);
    if (spec.check == "no_damage") return check;
    const bool duty = spec.check == "duty";
    auto limit = [&](double v) { return fmtValue(v * (duty ? 100 : 1), ""); };
    std::string range = spec.hi > 0 || spec.check == "range"
        ? limit(spec.lo) + " – " + limit(spec.hi) : "≥ " + limit(spec.lo);
    return spec.signal + " / " + check + " " + range;
}
} // namespace

void App::updateSpecResults() {
    if (specRev != doc.revision || specEpoch != doc.epoch()) {
        specRev = doc.revision;
        specEpoch = doc.epoch();
        specStress = {};
        specRes.clear();
        specDueAt = SDL_GetTicks() + 350;
    }
    if (!doc.specs.empty() && specDueAt && SDL_GetTicks() >= specDueAt && !editOpen) {
        ensureConn();
        specRes = checkSpecs(doc, conn);
        specDueAt = 0;
    }
}

void App::drawSpecBadge() {
    specBadge = {};
    if (readOnly || doc.specs.empty()) return;
    updateSpecResults();
    int pass = 0, unknown = 0;
    for (const auto& result : specRes) {
        if (result.error) ++unknown;
        else if (result.pass) ++pass;
    }
    const bool pending = specRes.size() != doc.specs.size();
    const bool failed = pass + unknown < (int)specRes.size();
    const auto label = pending ? tr("spec.wait") :
        trf("ai.specs.title", {std::to_string(pass), std::to_string(doc.specs.size())}) +
        (unknown ? " / ?" : "");
    const float s = ui.s;
    float width = std::min(rCanvas.w - 24*s, g.textWidth(label, 13*s) + 36*s);
    if (width <= 42*s) return;
    specBadge = {rCanvas.r() - width - 12*s, rCanvas.y + 12*s, width, 30*s};
    if (ui.button("spec-badge", specBadge, "", BTN_FLAT)) openSpecSheet();
    const auto color = failed ? ui.th.danger : pending || unknown ? ui.th.textDim : ui.th.ok;
    g.fillRoundRect(specBadge, 15*s, ui.th.panel);
    g.strokeRoundRect(specBadge, 15*s, std::max(1.f, s), color);
    g.fillCircle({specBadge.x + 14*s, specBadge.center().y}, 4*s, color);
    g.text({specBadge.x + 24*s, specBadge.center().y}, g.ellipsize(label, 13*s, width - 32*s), 13*s, ui.th.text, 0);
    ui.tooltip(specBadge, tr("spec.title"));
}

void App::openSpecSheet() {
    if (readOnly || startScreen) return;
    auto form = std::make_shared<SpecForm>();
    ui.scrollTo("spec-list", 0);
    ui.openSheet("specs", tr("spec.title"), 630, 570, [this, form](Rect body) {
        updateSpecResults();
        auto& f = *form;
        if (f.revision != doc.revision || f.epoch != doc.epoch()) {
            f.epoch = doc.epoch();
            f.advance = {};
            ensureConn();
            f.revision = doc.revision;
            f.previewKey.clear();
            f.signals.clear();
            for (const auto& p : doc.parts) {
                if (p.def->sim == "led" || p.def->sim == "motor" || p.def->sim == "buzzer")
                    f.signals.push_back(p.label);
            }
            for (int n = 0; n < conn.numNets(); ++n)
                if (!conn.netName(n).empty()) f.signals.push_back(conn.netName(n));
            if (f.signal.empty() && !f.signals.empty()) f.signal = f.signals.front();
        }
        float s = ui.s;
        auto& th = ui.th;
        const float x = body.x, w = body.w - 8*s, half = (w - 12*s)/2;
        const float row = 32*s;
        if (f.advance && f.advance()) {
            f.advance = {};
            specStress = std::move(f.sweep);
        }
        const bool scanned = !doc.specs.empty() && specStress.specs.size() == doc.specs.size();
        float itemH = (scanned ? 92 : 66)*s;
        float height = (scanned ? 296 : 268)*s + itemH * std::max<size_t>(1, doc.specs.size());
        float y = body.y + ui.beginScroll("spec-list", body, height);
        auto label = [&](float left, float top, float width, const std::string& text, uint32_t color) {
            auto fit = g.ellipsize(text, 13*s, width);
            g.text({left, top + 10*s}, fit, 13*s, color, 0);
            if (fit != text) ui.tooltip({left, top, width, 20*s}, text);
        };
        label(x, y, half, tr("spec.check"), th.textDim);
        label(x + half + 12*s, y, half, tr("spec.signal"), th.textDim);
        y += 21*s;
        ui.comboField("spec-kind", {x, y, half, row}, f.check,
            {"frequency", "duty", "mean", "range", "swing", "no_damage"}, false,
            [](const std::string& k) { return checkLabel(k); });
        const bool damage = f.check == "no_damage";
        if (!damage)
            ui.comboField("spec-signal", {x + half + 12*s, y, half, row}, f.signal, f.signals, true);
        else label(x + half + 12*s, y + 6*s, half, tr("spec.circuit"), th.text);
        y += 40*s;
        float third = (w - 20*s)/3;
        if (!damage) {
            label(x, y, third, tr("spec.min"), th.textDim);
            label(x + third + 10*s, y, third, tr(f.check == "range" ? "spec.max" : "spec.upper"), th.textDim);
            ui.textField("spec-low", {x, y+21*s, third, row}, f.low, "", true);
            ui.textField("spec-high", {x+third+10*s, y+21*s, third, row}, f.high, "", true);
        }
        float nx = damage ? x : x + 2*(third + 10*s);
        label(nx, y, x+w-nx, tr("spec.note"), th.textDim);
        ui.textField("spec-note", {nx, y+21*s, x+w-nx, row}, f.note, "", true);
        y += 62*s;
        Spec draft;
        draft.check = f.check;
        draft.signal = damage ? "circuit" : f.signal;
        draft.note = f.note;
        draft.author = "user";
        const bool range = f.check == "range";
        const bool duty = f.check == "duty";
        bool valid = damage || (parseLimit(f.low, draft.lo) &&
            (f.high.empty() ? !range : parseLimit(f.high, draft.hi) &&
             (range ? draft.hi > draft.lo : draft.hi > 0 && draft.hi >= draft.lo)) &&
            (range || f.check == "mean" || draft.lo >= 0) &&
            (!duty || (draft.lo <= 100 && draft.hi <= 100)));
        if (duty) { draft.lo /= 100; draft.hi /= 100; }
        std::string warning;
        if (!valid) warning = tr("spec.invalid");
        else if (!damage && !probeResolve(doc, conn, f.signal, nullptr)) warning = tr("spec.bad_signal");
        const std::string key = f.check + "\n" + f.signal + "\n" + f.low + "\n" + f.high;
        if (warning.empty() && f.previewKey != key) {
            Document sample = doc;
            sample.specs = {draft};
            f.preview = checkSpecs(sample, conn).front();
            f.previewKey = key;
        }
        if (warning.empty() && f.preview.error) warning = f.preview.measured;
        const float addW = std::min(114*s, w*.35f);
        Rect preview{x, y, w-addW-10*s, 46*s};
        g.fillRoundRect(preview, 7*s, th.field);
        float graphW = warning.empty() && !f.preview.shape.empty() ? preview.w*.32f : 0;
        if (graphW) waveform(g, {preview.x+9*s, y+9*s, graphW-8*s, 28*s}, f.preview, th.accent);
        label(preview.x+graphW+10*s, y+13*s, preview.w-graphW-18*s,
              warning.empty() ? trf("spec.preview", {reading(draft, f.preview)}) : warning,
              warning.empty() && f.preview.pass ? th.ok : th.danger);
        if (ui.button("spec-add", {x+w-addW, y+5*s, addW, 36*s}, tr("spec.add"), BTN_PRIMARY, false, warning.empty())) {
            checkpoint();
            doc.specs.push_back(draft);
            changed();
            updateSpecResults();
            ui.scrollTo("spec-list", 1e9f);
        }
        y += 62*s;
        const float scanW = std::min(170*s, w*.5f);
        label(x, y+6*s, w-scanW-6*s, trf("spec.saved", {std::to_string(doc.specs.size())}), th.text);
        auto scanLabel = f.advance ? trf("spec.cancel", {std::to_string(f.sweep.corners), std::to_string(f.sweep.total)})
                                   : tr("spec.scan");
        if (ui.button("spec-scan", {x+w-scanW, y, scanW, row}, scanLabel, BTN_NORMAL, false, !doc.specs.empty())) {
            // Run one case per frame. The form owns the job, so closing the sheet
            // or changing the design cancels it without publishing partial results.
            if (f.advance) f.advance = {};
            else f.advance = makeStressScan(doc, f.sweep);
        }
        y += 40*s;
        if (scanned) {
            label(x, y, w, trf("spec.cases", {std::to_string(specStress.corners)}) + " / " +
                (specStress.axes.empty() ? tr("spec.nominal") : specStress.axes) + " " + specStress.note, th.textDim);
            y += 28*s;
        }
        if (doc.specs.empty()) label(x, y, w, tr("spec.hint"), th.textDim);
        for (size_t i = 0; i < doc.specs.size(); ++i, y += itemH) {
            const auto& spec = doc.specs[i];
            const auto* result = i < specRes.size() ? &specRes[i] : nullptr;
            Rect card{x, y, w, itemH - 6*s};
            g.fillRoundRect(card, 8*s, th.field);
            float px = x+10*s, available = w-64*s;
            label(px, y+5*s, available, requirement(spec) + (spec.note.empty() ? "" : " / " + spec.note), th.text);
            float graph = result && !result->shape.empty() ? available*.28f : 0;
            if (graph) waveform(g, {px, y+30*s, graph-8*s, 21*s}, *result, th.accent);
            label(px + graph, y+30*s, available-graph, !result ? tr("spec.wait") :
                tr(result->error ? "spec.unknown" : result->pass ? "spec.pass" : "spec.fail") + " / " + reading(spec, *result),
                !result || result->error ? th.textDim : result->pass ? th.ok : th.danger);
            if (scanned && i < specStress.specs.size()) {
                const auto& p = specStress.specs[i];
                std::string summary = tr(p.holds ? "spec.holds" : !p.failsAt.empty() ? "spec.fail" : "spec.unknown");
                if (p.samples && spec.check != "no_damage")
                    summary += " / " + fmtValue(p.lo, "") + " – " + fmtValue(p.hi, p.unit);
                if (!p.failsAt.empty()) summary += " / " + p.failsAt + " " + p.failMeasured;
                if (p.error) summary += " / " + p.errorAt + " " + p.errorMessage;
                label(px, y+56*s, w-20*s, summary, p.holds ? th.ok : th.danger);
            }
            if (ui.iconButton("spec-remove-" + std::to_string(i), {x+w-42*s, y+12*s, 32*s, 32*s}, "close", "",
                              false, true, tr("spec.remove"))) {
                checkpoint();
                doc.specs.erase(doc.specs.begin() + i);
                changed();
                break;
            }
        }
        ui.endScroll();
    });
}
