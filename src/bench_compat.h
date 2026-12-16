#pragma once

#include "doc.h"

namespace bench {

// Reconstruct only the observed schema changes from a fresh built-in
// descriptor. Never remove fields from the user's snapshot for comparison.
// Pins, graphics, buses, simulation and all other fields must match byte for byte.
inline bool historicalInstrumentMatches(const PartInst& saved, const pv::ResourceSnapshot& current) {
    if (!saved.definition || !current || (saved.type!="sds824xhd" && saved.type!="tbs1052b" && saved.type!="sdg1032x" && saved.type!="utp1306")) return false;
    Json historical = current->projection();
    auto* part = historical.findMember("part");
    auto* variant = historical.findMember("variant");
    if (!part || !variant) return false;
    auto* props = part->findMember("properties");
    auto* geometry = variant->findMember("geometry_properties");
    auto* defs = part->findMember("propertyDefs");
    if (!props || !geometry || !defs || !defs->isArray()) return false;
    const auto original = saved.effectiveProps();
    auto omit = [&](const char* key, bool editor = true) {
        if (original.count(key) || !props->has(key) || !geometry->has(key)) return false;
        props->erase(key);
        geometry->erase(key);
        if (!editor) return true;
        Json kept = Json::array();
        for (const auto& item : defs->items()) if (item["key"].str()!=key) kept.push(item);
        if (kept.size()+1!=defs->size()) return false;
        *defs = std::move(kept);
        return true;
    };
    auto exact = [&]() {
        std::string bytes;
        return historical.canonicalize(bytes) && bytes==saved.definition->canonicalBytes();
    };
    if (saved.type=="sds824xhd") {
        for (auto key:{"serialProtocol","serialCondition","serialSecond","serialCS","serialPolarity","serialLevel2","serialBaud","serialId","serialValue"})
            if (!omit(key)) return false;
        for (size_t i=0;i<defs->size();++i) {
            auto* field=defs->findItem(i);
            auto key=(*field)["key"].str();
            if (key!="memoryDepth" && key!="triggerType") continue;
            Json options=Json::array();
            for (const auto& option:(*field)["options"].items())
                if (option.str()!="Serial" && option.str()!="1M") options.push(option);
            field->set("options",std::move(options));
        }
        if (exact()) return true;
        for (auto key:{"memoryDepth","upperLevel","lowerLevel","timeLimit","upperTime","dropout","edgeNumber"})
            if (!omit(key)) return false;
        for (size_t i=0;i<defs->size();++i) {
            auto* field=defs->findItem(i);
            if ((*field)["key"].str()!="triggerType") continue;
            Json options=Json::array();
            options.push("Edge");
            options.push("Pulse");
            field->set("options",std::move(options));
        }
        return exact();
    }
    if (saved.type=="utp1306") return omit("mains") && (exact() || (omit("ripple") && exact()));
    if (saved.type=="tbs1052b") {
        if (!omit("triggerCoupling") || !omit("holdoff")) return false;
        if (exact()) return true;
        for (auto key : {"bw1","bw2","invert1","invert2","fine1","fine2"})
            if (!omit(key)) return false;
        if (exact()) return true;
        // Earlier scopes have no average count and expose only two choices.
        for (auto key : {"delay","triggerType","pulseWhen","pulseWidth","averages"})
            if (!omit(key)) return false;
        for (size_t i=0; i<defs->size(); ++i) {
            auto* field = defs->findItem(i);
            if ((*field)["key"].str()!="acquire") continue;
            Json options = Json::array();
            options.push("Sample");
            options.push("Peak Detect");
            field->set("options",std::move(options));
        }
        if (exact()) return true;
        // 50a90ad added acquisition mode. Earlier scopes had neither mode.
        if (!omit("triggerMode")) return false;
        if (exact()) return true;
        if (!omit("acquire")) return false;
        if (exact()) return true;
        // The initial bench preview predated coupling and trace positioning.
        if (!omit("couple1") || !omit("couple2")) return false;
        for (auto key : {"display1","display2","pos1","pos2"}) if (!omit(key,false)) return false;
    } else {
        if (!omit("mains")) return false;
        for (auto ch : {"1","2"})
            for (auto key : {"rise","fall","delay","stdev","mod","modShape","modFreq","modDepth","fmDev","pmDev","hop","pwmDev","burst","burstCycles","burstPeriod","burstPhase","burstDelay"})
                if (!omit((std::string(key)+ch).c_str())) return false;
        for (size_t i=0; i<defs->size(); ++i) {
            auto* field = defs->findItem(i);
            auto key = (*field)["key"].str();
            if (key!="wave1" && key!="wave2") continue;
            Json options = Json::array();
            for (auto wave : {"Sine","Square","Triangle","Arb"}) options.push(wave);
            field->set("options",std::move(options));
        }
        if (exact()) return true;
        for (auto ch : {"1","2"})
            for (auto key : {"sweep","sweepDir","sweepStart","sweepStop","sweepTime"})
                if (!omit((std::string(key)+ch).c_str())) return false;
        if (exact()) return true;
        // Older generators use the default DDS interpolation.
        if (!omit("arbMode1") || !omit("arbMode2")) return false;
        if (exact()) return true;
        auto* graphics = part->findMember("graphics");
        auto* front = graphics ? graphics->findMember("breadboard") : nullptr;
        if (!front || !front->isArray()) return false;
        for (size_t i=0;i<front->size();++i) {
            auto* item = front->findItem(i);
            if ((*item)["k"].str()!="text") continue;
            for (auto ch : {"1","2"}) {
                const auto prefix = std::string("CH")+ch+"   ";
                if (saved.prop(std::string("wave")+ch)=="Triangle" && (*item)["text"].str()==prefix+"Ramp")
                    item->set("text",prefix+"Triangle");
            }
        }
        if (exact()) return true;
        // d42fb2f predates load calibration, Ramp symmetry and polarity.
        for (auto key : {"load1","symmetry1","polarity1","load2","symmetry2","polarity2"})
            if (!omit(key)) return false;
        if (exact()) return true;
        // The initial generator preview also listed Off in both wave menus.
        for (size_t i=0;i<defs->size();++i) {
            auto* field = defs->findItem(i);
            auto key = (*field)["key"].str();
            if (key!="wave1" && key!="wave2") continue;
            Json options = Json::array();
            options.push("Off");
            for (const auto& option : (*field)["options"].items()) options.push(option);
            field->set("options",std::move(options));
        }
    }
    return exact();
}

// Run on a copy before changing its properties. A name alone is insufficient
// to replace an imported or derived definition with a built-in generator.
inline bool preparePropertyEdit(const Document& doc, PartInst& part) {
    if (!part.definition) return true;
    PartInst candidate = part;
    candidate.props = part.effectiveProps();
    candidate.definition = {};
    candidate.refresh();
    pv::ResourceSnapshot current;
    if (!doc.freezePartResource(candidate,current,nullptr)) return false;
    if (!(current->ref()==part.definition->ref()) && !historicalInstrumentMatches(part,current)) return false;
    part = std::move(candidate);
    return true;
}

} // namespace bench
