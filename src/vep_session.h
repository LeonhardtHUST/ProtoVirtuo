// One clock owner per document. Both the GUI and its MCP bridge use this on
// the document thread. The standalone MCP server owns a private instance.
#pragma once
#include "tools.h"
#include <memory>
#include <optional>

namespace pv::vep {

struct Session {
    std::string epoch;
    std::string documentEpoch;
    int revision = -1;
    int tick = 0;  // next window
    double period = 0;
    int delayTicks = 0;  // informational; the external line owns its history
    bool paused = false;
    bool failed = false;
    std::set<int> pressed;
    Window bindings;
    Connectivity connectivity;
    std::unique_ptr<Simulator> solver;
    std::optional<SimResult> frame;

    bool active() const { return solver != nullptr; }
    bool stale(const Document& doc) const {
        return active() && (revision != doc.revision || documentEpoch != doc.epoch());
    }
    void stop() { *this = Session{}; }

    void start(const Document& doc, std::string id, double seconds, Window ports) {
        failed = false;
        connectivity.buildForProject(doc);
        solver = std::make_unique<Simulator>();
        bindings = std::move(ports);
        revision = doc.revision;
        documentEpoch = doc.epoch();
        epoch = std::move(id);
        period = seconds;
    }

    // Caller checks the epoch, tick and all inputs before advancing. An
    // unsuccessful solver cannot be rolled back, so discard its entire state.
    bool advance(const Document& doc, const Window& inputs, std::string& error) {
        auto result = solver->step(doc, connectivity, pressed, period, false, inputs);
        if (result.solveFailed || result.ports.size() != bindings.size()) {
            error = result.message;
            stop();
            failed = true;
            return false;
        }
        solver->time = result.time = ++tick * period;
        frame = std::move(result);
        return true;
    }
};

}  // namespace pv::vep
