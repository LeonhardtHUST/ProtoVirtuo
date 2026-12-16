// Session-local bench acquisition for stdio, or a binding to the GUI's actual
// simulator on the main thread. No solver state is serialized with a design.
#pragma once

#include "bench.h"
#include "connectivity_graph.h"
#include "tools.h"
#include <functional>
#include <utility>

namespace pv::mcp {

class BenchSession {
    Simulator standalone_;
    SimResult result_;
    int revision_ = -1;
    std::string epoch_;
    Simulator* simulator_ = &standalone_;
    const SimResult* frame_ = &result_;
    const int* liveRevision_ = nullptr;
    const bool* liveOn_ = nullptr;
    std::function<void()> start_;

public:
    void bind(Simulator& solver, const SimResult& frame, const bool& on, const int& revision,
              std::function<void()> start) {
        simulator_ = &solver;
        frame_ = &frame;
        liveOn_ = &on;
        liveRevision_ = &revision;
        start_ = std::move(start);
    }

    bool live() const { return liveOn_ != nullptr; }
    const SimResult* frame(const Document& doc) const {
        if (live()) return *liveOn_ && *liveRevision_ == doc.revision ? frame_ : nullptr;
        return epoch_ == doc.epoch() && revision_ == doc.revision ? frame_ : nullptr;
    }
    const char* state(const Document& doc, int id) const {
        if (live() ? !*liveOn_ : !frame(doc)) return "idle";
        switch (simulator_->acquisition(id)) {
            case Simulator::Acquisition::Run: return "run";
            case Simulator::Acquisition::Single: return "single";
            case Simulator::Acquisition::Stop: return "stop";
        }
        return "idle";
    }

    // The GUI owns its clock. Standalone callers advance an explicit duration
    // in solver-limited slices and can continue the same record with "step".
    Json control(const Document& doc, int id, const std::string& action, double seconds, double noisePercent) {
        if (live()) {
            if (!*liveOn_) start_();
        } else if (!frame(doc)) {
            standalone_.reset();
            result_ = {};
            epoch_ = doc.epoch();
            revision_ = doc.revision;
        }
        if (!live() && (action=="run" || action=="single")) {
            standalone_.scopeNoiseEnabled = noisePercent>0;
            standalone_.scopeNoisePercent = noisePercent;
        }
        using Mode = Simulator::Acquisition;
        if (action == "run") simulator_->acquire(id, Mode::Run);
        if (action == "single") simulator_->acquire(id, Mode::Single);
        if (action == "stop") simulator_->acquire(id, Mode::Stop);
        if (action == "force") simulator_->forceTrigger(id);
        Json out = Json::object();
        if (!live() && action != "stop") {
            Connectivity conn;
            conn.buildForProject(doc);
            const double begin = standalone_.time;
            for (int i = 0; i < 128 && standalone_.time - begin < seconds * (1 - 1e-9); ++i) {
                result_ = standalone_.step(doc, conn, {}, seconds - (standalone_.time - begin), true);
                if (standalone_.acquisition(id) == Mode::Stop) break;
            }
            out.set("advancedSeconds", standalone_.time - begin);
            out.set("budgetLimited", standalone_.time - begin < seconds * (1 - 1e-9) &&
                                     standalone_.acquisition(id) != Mode::Stop);
        }
        out.set("live", live());
        out.set("state", state(doc,id));
        out.set("part", id);
        return out;
    }

    Json read(const Document& doc, const PartInst& p, int offset, int limit) const {
        Json out = Json::object();
        out.set("live", live());
        out.set("part", p.id);
        out.set("state", state(doc,p.id));
        const auto props = p.effectiveProps();
        out.set("secondsPerDiv", bench::timeDiv(props));
        out.set("delaySeconds", bench::delay(props));
        out.set("offset", offset);
        out.set("total", 0);
        const SimResult* r = frame(doc);
        if (!r) return out;
        out.set("simulatedSeconds", r->time);
        auto status = r->scopeStatus.find(p.id);
        if (status != r->scopeStatus.end()) {
            using State = SimResult::TriggerState;
            const char* trigger = "armed";
            switch (status->second.trigger) {
                case State::Armed: break;
                case State::Ready: trigger = "ready"; break;
                case State::Triggered: trigger = "triggered"; break;
                case State::Auto: trigger = "auto"; break;
                case State::Scan: trigger = "scan"; break;
                case State::Stop: trigger = "stop"; break;
                case State::Complete: trigger = "complete"; break;
            }
            out.set("trigger", trigger);
            out.set("noisePercent", status->second.noisePercent);
            if (status->second.averageTarget) {
                out.set("acquire", "Average");
                out.set("averageCount", status->second.averageCount);
                out.set("averageTarget", status->second.averageTarget);
            } else out.set("acquire", status->second.peak ? "Peak Detect" : "Sample");
        }
        auto x = r->scopeX.find(p.id);
        auto trace = r->scope.find(p.id);
        auto values = r->scopeReadings.find(p.id);
        if (x==r->scopeX.end() || trace==r->scope.end() || values==r->scopeReadings.end()) return out;
        int total = (int)x->second.size();
        out.set("total", total);
        auto slice = [&](const std::vector<float>& source) {
            Json points = Json::array();
            for (int i=offset; i<total && i-offset<limit; ++i) points.push(source[(size_t)i]);
            return points;
        };
        out.set("x", slice(x->second));
        Json channels = Json::object();
        for (int k=0;k<2;++k) {
            const auto& y = trace->second[k];
            if (y.empty() || y.size()!=x->second.size()) continue;
            Json channel = Json::object();
            const auto& measurement = values->second[k];
            channel.set("minV", measurement.low);
            channel.set("maxV", measurement.high);
            channel.set("meanV", measurement.mean);
            channel.set("vpp", measurement.high-measurement.low);
            if (measurement.hz>0) channel.set("frequencyHz", measurement.hz);
            channel.set("volts", slice(y));
            channels.set(k ? "CH2":"CH1",channel);
        }
        out.set("channels",channels);
        return out;
    }
};

}  // namespace pv::mcp
