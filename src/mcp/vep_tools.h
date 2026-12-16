// VEP/1 lockstep adapter. A rejected request must never charge a capacitor
// twice or leave partially updated inputs for the next window.
#pragma once
#include "vep_session.h"
#include <cmath>
#include <limits>

namespace pv::mcp {

struct VepError {
    std::string code, pointer, message;
};

inline void requireVep(bool ok, const std::string& path, const std::string& message,
                       const char* code = "VEP_INVALID") {
    if (!ok) throw VepError{code, "/arguments" + path, message};
}

inline vep::Window vepBindings(const Document& doc, const Json& bindings) {
    vep::Window window;
    requireVep(bindings.size() > 0 && bindings.size() <= 128, "/bindings", "Bind 1 to 128 virtual parts");
    for (const auto& item : bindings.items()) {
        const auto path = "/bindings/" + std::to_string(window.size());
        const int id = item["part"].i();
        const auto* part = doc.part(id);
        requireVep(part && part->virtualElectrical() && !window.count(id), path + "/part",
                   "Expected a unique VEP part id from action=list");
        auto& port = window[id];
        using vep::Mode;
        const auto& mode = item["mode"].str();
        if (mode == "line") port.mode = Mode::Line;
        else if (mode == "source") port.mode = Mode::Source;
        else if (mode == "twoport") port.mode = Mode::TwoPort;
        requireVep((port.mode == Mode::TwoPort) == (part->def->sim == "vep_twoport"),
                   path + "/mode", "Only vep_twoport accepts and requires mode=twoport");
        if (port.mode == Mode::Line || port.mode == Mode::Source) {
            port.resistance = item["resistance_ohm"].num();
            requireVep(port.resistance >= 1e-3 && port.resistance <= 1e9, path + "/resistance_ohm",
                       "Source and line require resistance_ohm in [0.001, 1e9]");
        } else {
            requireVep(!item.has("resistance_ohm"), path + "/resistance_ohm", "Unexpected resistance");
        }
    }
    return window;
}

inline vep::Window vepInputs(const vep::Window& bindings, const Json& inputs) {
    using vep::Mode;
    vep::Window window = bindings;
    std::set<int> seen;
    for (const auto& item : inputs.items()) {
        const auto path = "/inputs/" + std::to_string(seen.size());
        const int id = item["part"].i();
        requireVep(window.count(id) && seen.insert(id).second, path + "/part", "Unbound or repeated part");
        auto& port = window.at(id);
        requireVep(port.mode != Mode::Observe && item.size() == 2, path, "Supply one value per driven port");
        if (port.mode == Mode::TwoPort) {
            const auto& y = item["y_S"].items();
            requireVep(y.size() == 4, path + "/y_S", "Supply [Y11,Y12,Y21,Y22] in siemens");
            for (size_t k = 0; k < 4; ++k) {
                port.y[k] = y[k].num();
                requireVep(std::abs(port.y[k]) <= 1e3, path + "/y_S", "Admittance exceeds 1000 S");
            }
            const auto& m = port.y;
            const double cross = std::abs(m[1] + m[2]) / 2;
            requireVep(m[0] >= 0 && m[3] >= 0 && cross <= std::sqrt(m[0]) * std::sqrt(m[3]) *
                       (1 + 4 * std::numeric_limits<double>::epsilon()), path + "/y_S",
                       "The symmetric part of Y must be positive semidefinite");
        } else {
            const char* field = port.mode == Mode::Line ? "a_V" : "e_V";
            port.voltage = item[field].num();
            requireVep(item.has(field) && std::abs(port.voltage) <= 1e6, path + "/" + field,
                       std::string("Supply ") + field + " in [-1e6,1e6] volts");
        }
    }
    for (const auto& [id, port] : window)
        requireVep(port.mode == Mode::Observe || seen.count(id), "/inputs", "Missing input for part " + std::to_string(id));
    return window;
}

inline Json vepCall(vep::Session& session, const Document& doc, const Json& a, std::string (*newEpoch)()) {
    const auto& action = a["action"].str();
    const bool start = action == "start", step = action == "step", stop = action == "stop";
    const bool pause = action == "pause" || action == "resume";
    for (const auto& [key, value] : a.members()) {
        const bool allowed = key == "action" || (start && (key == "step_s" || key == "bindings" || key == "delay_ticks")) ||
            ((step || stop || pause) && key == "epoch") || (step && (key == "tick" || key == "inputs"));
        requireVep(allowed, "/" + key, "Unexpected field for " + action);
    }
    if (session.stale(doc)) session.stop();
    Json out = Json::object();
    if (action == "list") {
        Json list = Json::array();
        for (const auto& p : doc.parts) {
            if (!p.virtualElectrical()) continue;
            Json row = Json::object();
            row.set("part", p.id);
            row.set("label", p.label);
            row.set("kind", p.def->sim);
            list.push(std::move(row));
        }
        out.set("ports", std::move(list));
        return out;
    }
    if (start) {
        requireVep(!session.active(), "/action", "Stop the current VEP session first", "VEP_BUSY");
        const double h = a["step_s"].num();
        requireVep(h >= 1e-9 && h <= .01, "/step_s", "step_s must be in [1e-9,0.01]");
        auto ports = vepBindings(doc, a["bindings"]);
        if (a.has("delay_ticks"))
            requireVep(ports.size() == 1 && ports.begin()->second.mode == vep::Mode::Line &&
                       a["delay_ticks"].i() >= 1 && a["delay_ticks"].i() <= 1000000, "/delay_ticks",
                       "Only a single line may report its external delay (1 to 1000000 windows)");
        session.start(doc, newEpoch(), h, std::move(ports));
        session.delayTicks = a["delay_ticks"].i();
    }
    if (step || stop || pause) {
        requireVep(session.active() && a["epoch"].str() == session.epoch, "/epoch",
                   "VEP session missing or invalidated by an edit", "VEP_STALE");
        if (stop) session.stop();
        if (pause) session.paused = action == "pause";
    }
    if (step) {
        requireVep(!session.paused, "/action", "Resume the session before stepping", "VEP_PAUSED");
        requireVep(a.has("tick") && a["tick"].num() == session.tick && session.tick < std::numeric_limits<int>::max(),
                   "/tick", "Expected next VEP tick " + std::to_string(session.tick), "VEP_TICK");
        auto inputs = vepInputs(session.bindings, a["inputs"]);
        std::string error;
        if (!session.advance(doc, inputs, error)) throw VepError{"VEP_SOLVE", "/arguments/inputs", error};
        Json rows = Json::array();
        for (const auto& [id, r] : session.frame->ports) {
            const auto mode = inputs.at(id).mode;
            Json row = Json::object();
            row.set("part", id);
            row.set("v_V", r.v);
            if (mode != vep::Mode::Observe) row.set("i_A", r.i);
            if (mode == vep::Mode::Line) row.set("b_V", r.outgoing);
            if (mode == vep::Mode::TwoPort) {
                row.set("v2_V", r.v2);
                row.set("i2_A", r.i2);
            }
            rows.push(std::move(row));
        }
        out.set("samples", std::move(rows));
    }
    out.set("active", session.active());
    if (session.active()) {
        out.set("epoch", session.epoch);
        out.set("paused", session.paused);
        out.set("tick", session.tick);
        out.set("step_s", session.period);
        out.set("time_s", session.tick * session.period);
    }
    return out;
}

}  // namespace pv::mcp
