// Session-local bench acquisition for stdio, or a binding to the GUI's actual
// simulator on the main thread. No solver state is serialized with a design.
#pragma once

#include "bench.h"
#include "scope_analysis.h"
#include "scope_measurements.h"
#include "scope_spectrum.h"
#include "sds_decode.h"
#include "connectivity_graph.h"
#include "tools.h"
#include "vep_session.h"
#include <functional>
#include <utility>

namespace pv::mcp {

// mathTrace accepts the original two-channel operation names. A four-channel
// instrument can apply those same operations to its second input pair.
inline std::string secondPairMath(const std::string& op) {
    if (op=="CH3-CH4") return "CH1-CH2";
    if (op=="CH4-CH3") return "CH2-CH1";
    if (op=="CH3+CH4") return "CH1+CH2";
    if (op=="CH3*CH4") return "CH1*CH2";
    return {};
}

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
    const vep::Session* virtualClock_ = nullptr;
    bool external(const Document& doc) const {
        return virtualClock_ && virtualClock_->active() && !virtualClock_->stale(doc);
    }

public:
    void bind(Simulator& solver, const SimResult& frame, const bool& on, const int& revision,
              std::function<void()> start) {
        simulator_ = &solver;
        frame_ = &frame;
        liveOn_ = &on;
        liveRevision_ = &revision;
        start_ = std::move(start);
    }

    void useClock(const vep::Session& clock) {
        virtualClock_ = &clock;
        if (!live()) {
            revision_ = -1;
            result_ = {};
        }
    }
    bool live() const { return liveOn_ != nullptr; }
    const SimResult* frame(const Document& doc) const {
        if (external(doc)) {
            if (virtualClock_->frame) return &*virtualClock_->frame;
            if (!live() || !virtualClock_->tick) return nullptr;
        }
        if (live()) return *liveOn_ && *liveRevision_ == doc.revision ? frame_ : nullptr;
        return epoch_ == doc.epoch() && revision_ == doc.revision ? frame_ : nullptr;
    }
    const char* state(const Document& doc, int id) const {
        if (!external(doc) && (live() ? !*liveOn_ : !frame(doc))) return "idle";
        auto* solver = external(doc) ? virtualClock_->solver.get() : simulator_;
        switch (solver->acquisition(id)) {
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

    Json read(const Document& doc, const PartInst& p, int offset, int limit, const Json& args) const {
        Json out = Json::object();
        out.set("live", live());
        out.set("part", p.id);
        out.set("state", state(doc,p.id));
        out.set("channelCount",p.scopeChannels());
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
            for (int i=offset; i<(int)source.size() && i-offset<limit; ++i) points.push(source[(size_t)i]);
            return points;
        };
        const auto payload=args["payload"].str();
        const auto op=args["analysis"].str();
        const auto upperOp=secondPairMath(op);
        const auto source=args["source"].str(upperOp.empty()?"CH1":"CH3");
        if (payload!="analysis") out.set("x", slice(x->second));
        Json channels = Json::object();
        for (int k=0;payload!="analysis" && k<p.scopeChannels();++k) {
            if (payload=="source" && source!="CH"+std::to_string(k+1)) continue;
            const auto& y = trace->second[k];
            if (y.empty() || y.size()!=x->second.size()) continue;
            Json channel = Json::object();
            const auto n = std::to_string(k+1);
            channel.set("voltsPerDiv",bench::voltsDiv(props,k));
            channel.set("visible",p.prop((p.scopeChannels()==4?"show":"display")+n)!="Off");
            channel.set("positionDiv",bench::position(props,k));
            const auto& measurement = values->second[k];
            channel.set("minV", measurement.low);
            channel.set("maxV", measurement.high);
            channel.set("meanV", measurement.mean);
            channel.set("vpp", measurement.high-measurement.low);
            if (measurement.hz>0) channel.set("frequencyHz", measurement.hz);
            channel.set("volts", slice(y));
            channels.set("CH"+n,channel);
        }
        if (payload!="analysis") out.set("channels",channels);
        if (args.has("analysis")) {
            Json data = Json::object();
            data.set("type",op);
            const int k = source=="CH4"?3:source=="CH3"?2:source=="CH2"?1:0;
            const int base = k - k%2;
            data.set("source",source);
            auto pair = [&] {
                return std::array<std::vector<float>,2>{trace->second[base],trace->second[base+1]};
            };
            const auto& y = trace->second[k];
            const double span = 10*bench::timeDiv(props);
            auto put = [&](const char* name,double value) {
                if (std::isfinite(value)) data.set(name,value);
            };
            if (op=="UART" || op=="I2C" || op=="SPI" || op=="CAN" || op=="LIN") {
                sds::Decode cfg;
                cfg.protocol=op;
                cfg.source=k;
                auto input=[](const std::string& name) {
                    return name=="Off"?-1:name=="CH4"?3:name=="CH3"?2:name=="CH2"?1:0;
                };
                const auto second=args["second"].str("CH2");
                cfg.second=input(second);
                cfg.miso=input(args["miso"].str("Off"));
                cfg.cs=input(args["cs"].str("CH3"));
                cfg.csType=args["csType"].str(cfg.csType);
                cfg.falling=args["falling"].boolean(cfg.falling);
                cfg.timeout=args["timeout"].num(cfg.timeout);
                cfg.threshold=args["threshold"].num(op=="CAN"?3.:cfg.threshold);
                cfg.threshold2=args["threshold2"].num(op=="CAN"?2.:cfg.threshold2);
                cfg.threshold3=args["threshold3"].num(cfg.threshold3);
                cfg.threshold4=args["threshold4"].num(cfg.threshold4);
                cfg.baud=args["baud"].i(op=="CAN"?500000:op=="LIN"?19200:cfg.baud);
                cfg.bits=args["bits"].i(cfg.bits);
                cfg.stop=args["stop"].num(cfg.stop);
                cfg.parity=args["parity"].str(cfg.parity);
                cfg.idleHigh=args["idleHigh"].boolean(cfg.idleHigh);
                cfg.msb=args["msb"].boolean(op=="SPI");
                cfg.includeRW=args["includeRW"].boolean(cfg.includeRW);
                // Decode before paging: a start edge and its stop bit can be on different pages.
                const auto frames=sds::decode(x->second,trace->second,span,cfg);
                const double delay=bench::delay(props);
                Json page=Json::array();
                for (int i=offset; i<int(frames.size()) && i-offset<limit; ++i) {
                    const auto& f=frames[i];
                    Json row=Json::object(), bytes=Json::array();
                    row.set("channel","CH"+std::to_string(f.channel+1));
                    row.set("start",f.start);
                    row.set("end",f.end);
                    row.set("startSeconds",(f.start-.5)*span+delay);
                    row.set("endSeconds",(f.end-.5)*span+delay);
                    for (int value:f.data) bytes.push(value);
                    row.set("data",bytes);
                    row.set("error",f.error);
                    if (op=="SPI") {
                        Json words=Json::array();
                        for (auto word:f.words) words.push(int64_t(word));
                        row.set("words",words);
                    }
                    if (op=="LIN" || op=="I2C" || op=="CAN") row.set("address",f.address);
                    if (op=="LIN") row.set("checksum",f.checksum);
                    if (op=="CAN") {
                        row.set("extended",f.extended);
                        row.set("remote",f.remote);
                        row.set("length",f.length);
                        row.set("crc",f.crc);
                    }
                    if (op=="I2C") row.set("read",f.read);
                    if (op=="I2C" || op=="CAN") {
                        Json ack=Json::array();
                        for (bool bit:f.ack) ack.push(bit);
                        row.set("ack",ack);
                    }
                    page.push(row);
                }
                if (op!="LIN") data.set("second",second);
                if (op=="SPI") {
                    data.set("miso",args["miso"].str("Off"));
                    data.set("csType",cfg.csType);
                    if (cfg.csType!="Clock Timeout") data.set("cs",args["cs"].str("CH3"));
                }
                data.set("total",int(frames.size()));
                data.set("frames",page);
            } else if (op=="FFT") {
                auto window = args["window"].str("Hanning");
                auto f = bench::spectrum(x->second,y,span,window);
                data.set("window",window);
                data.set("total",int(f.db.size()));
                if (f.count) {
                    data.set("binHz",f.binHz);
                    data.set("sampleRateHz",f.rate);
                    data.set("inputPoints",f.count);
                    data.set("peakHz",f.peak*f.binHz);
                    data.set("peakDbV",f.db[f.peak]);
                    data.set("dbV",slice(f.db));
                }
            } else if (op=="Time" || op=="Amplitude") {
                bool time = op=="Time";
                auto c = bench::cursors(x->second,y,span,bench::delay(props),
                    args["cursor1"].num(time?.25:-1.),args["cursor2"].num(time?.75:1.),time);
                put("t1Seconds",c.t1); put("t2Seconds",c.t2); put("deltaSeconds",c.dt);
                put("reciprocalHz",c.hz); put("v1",c.v1); put("v2",c.v2); put("deltaV",c.dv);
                put("meanV",c.mean); put("rmsV",c.rms);
            } else if (op=="Measure") {
                double noise = status==r->scopeStatus.end()?0:status->second.noiseRms[k];
                auto m = bench::measureTrace(x->second,y,span,noise);
                put("rmsV",m.rms); put("areaVs",m.area); put("periodSeconds",m.period);
                put("riseSeconds",m.rise); put("fallSeconds",m.fall); put("dutyPercent",m.duty);
                put("positiveWidthSeconds",m.positiveWidth); put("negativeWidthSeconds",m.negativeWidth);
                put("cycleRmsV",m.cycleRms); put("cycleMeanV",m.cycleMean);
                std::array<double,2> pairNoise{};
                if (status!=r->scopeStatus.end())
                    pairNoise = {status->second.noiseRms[base],status->second.noiseRms[base+1]};
                auto all = bench::measurements(x->second,pair(),k-base,span,args["cursor1"].num(.25),
                    args["cursor2"].num(.75),args.has("cursor1") || args.has("cursor2"),pairNoise);
                data.set("pairedSource","CH"+std::to_string((k^1)+1));
                Json snapshot = Json::object();
                for (int i=0;i<bench::measurementCount;++i) if (std::isfinite(all[i])) {
                    Json entry = Json::object();
                    entry.set("value",all[i]);
                    entry.set("unit",bench::measurementUnit(i));
                    snapshot.set(bench::measurementName(i),entry);
                }
                data.set("snapshot",snapshot);
            } else {
                // Compute only the requested page, even on a million-point record.
                int left=base, right=base+1;
                auto operation=upperOp.empty()?op:upperOp;
                if (op=="Add" || op=="Subtract" || op=="Multiply") {
                    left=k;
                    const auto second=args["second"].str();
                    right=second.back()-'1';
                    data.set("second",second);
                    operation=op=="Add"?"CH1+CH2":op=="Subtract"?"CH1-CH2":"CH1*CH2";
                }
                if (operation=="CH2-CH1") std::swap(left,right);
                const auto& a=trace->second[left];
                const auto& b=trace->second[right];
                Json page=Json::array();
                if (a.size()==b.size() && !(status!=r->scopeStatus.end() && status->second.peak))
                    for (int i=offset;i<int(a.size()) && i-offset<limit;++i)
                        page.push(operation=="CH1*CH2"?a[i]*b[i]:operation=="CH1+CH2"?a[i]+b[i]:a[i]-b[i]);
                data.set("unit",operation=="CH1*CH2"?"VV":"V");
                data.set("values",page);
            }
            out.set("analysis",data);
        }
        return out;
    }
};

}  // namespace pv::mcp
