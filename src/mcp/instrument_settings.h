#pragma once

#include "bench.h"
#include "sds_decode.h"
#include <cstdlib>
#include <map>

namespace pv::mcp {

// Build the writable inventory from the built-in model, never from arbitrary
// properties already present in a saved design. Keep snapshot hashes unchanged.
struct Setting {
    std::vector<std::string> choices;
    std::string unit;
    double low=-INFINITY, high=INFINITY;
    bool integral=false, arb=false, peakToPeak=false;

    Json describe() const {
        Json j=Json::object();
        if (!choices.empty()) {
            Json values=Json::array();
            for (const auto& v:choices) values.push(v);
            j.set("options",values);
        }
        if (arb) j.set("format","CSV of 2..16384 values in [-1,1]");
        if (!unit.empty()) j.set("unit",unit);
        if (std::isfinite(low)) j.set("min",low);
        if (std::isfinite(high)) j.set("max",high);
        if (integral) j.set("integer",true);
        if (unit=="Ω") j.set("alternative","HiZ");
        return j;
    }

    bool accepts(const std::string& text) const {
        if (text.find('\0')!=std::string::npos) return false;
        if (!choices.empty()) return std::find(choices.begin(),choices.end(),text)!=choices.end();
        if (arb) {
            bench::Channel ch({},0);
            return ch.parsePoints(text);
        }
        if (unit=="Ω" && text=="HiZ") return true;
        // parseSI intentionally accepts trailing text for legacy files.
        // External writes must consume the entire unit, including its prefix.
        char* end=nullptr;
        std::strtod(text.c_str(),&end);
        if (end==text.c_str()) return false;
        while (*end==' ') ++end;
        std::string suffix=end;
        if (suffix!=unit && !suffix.empty()) {
            if (unit.empty() || unit=="div" || unit=="%" || unit=="°") return false;
            if (suffix.rfind("µ",0)==0) suffix.erase(0,2);
            else if (std::string("pnumkKMG").find(suffix[0])!=std::string::npos) suffix.erase(0,1);
            if (!suffix.empty() && suffix!=unit && !(peakToPeak && suffix=="Vpp")) return false;
        }
        double v=parseSI(text,NAN);
        return std::isfinite(v) && v>=std::nextafter(low,-INFINITY) && v<=std::nextafter(high,INFINITY) && (!integral || v==std::trunc(v));
    }
};

using Settings=std::map<std::string,Setting>;
inline Settings instrumentSettings(const std::string& type,const Props& candidate) {
    Settings fields;
    const auto def=getPartDef(type,{});
    if (!def) return fields;
    for (const auto& pd:def->propDefs) fields[pd.key].choices=pd.options;
    auto number=[&](std::string key,std::string unit,double lo=-INFINITY,double hi=INFINITY,bool integer=false) {
        fields[key]={{},unit,lo,hi,integer};
    };
    if (type=="utp1306") {
        for (auto key:{"voltage","ovp","m1V","m2V","m3V"}) number(key,"V",0,32);
        for (auto key:{"limit","ocp","m1A","m2A","m3A"}) number(key,"A",0,6);
    } else if (type=="sdg1032x") {
        for (int i=0;i<2;++i) {
            std::string n=std::to_string(i+1);
            bench::Channel ch(candidate,i);
            fields["arb"+n].arb=true;
            for (auto key:{"hz","hop","sweepStart","sweepStop"}) number(key+n,"Hz",ch.minimumHz,ch.maximumHz);
            number("vpp"+n,"V",.002,ch.voltageLimit()*2);
            fields["vpp"+n].peakToPeak=true;
            number("offset"+n,"V",ch.peak-ch.voltageLimit(),ch.voltageLimit()-ch.peak);
            number("load"+n,"Ω",50,100000);
            number("phase"+n,"°",-360,360);
            number("symmetry"+n,"%",0,100);
            number("duty"+n,"%",100*ch.minDuty,100*(1-ch.minDuty));
            number("stdev"+n,"V",0,10);
            number("sweepTime"+n,"s",.001,500);
            number("burstCycles"+n,"",1,std::min(1e6,1000*ch.hz),true);
            number("burstPhase"+n,"°",0,360);
            number("burstPeriod"+n,"s",1e-6,1000);
            number("burstDelay"+n,"s",0,100);
            number("delay"+n,"s",0,1/ch.hz);
            for (auto key:{"rise","fall"}) number(key+n,"s",16.8e-9,ch.maxEdge);
            number("modFreq"+n,"Hz",.001,ch.modulation=="ASK" || ch.modulation=="FSK"?50000:20000);
            number("modDepth"+n,"%",0,120);
            number("fmDev"+n,"Hz",0,std::min(ch.hz,ch.maximumHz-ch.hz));
            number("pmDev"+n,"°",0,360);
            number("pwmDev"+n,"s",0,ch.maxPwmDev);
        }
    } else if (type=="tbs1052b" || type=="sds824xhd") {
        const bool hd=type=="sds824xhd";
        number("timeDiv","s",hd?1e-9:5e-9,hd?1000:50);
        const double half=5*bench::timeDiv(candidate);
        number("delay","s",-half,half);
        number("level","V",-300,300);
        number("holdoff","s",0,hd?30:10);
        number("pulseWidth","s",33e-9,10);
        for (int i=1;i<=(hd?4:2);++i) {
            auto n=std::to_string(i);
            number("scale"+n,"V",hd?.0005:.002,hd?10:5);
            number((hd?"position":"pos")+n,"div",-4,4);
            if (!hd) fields["display"+n].choices={"On","Off"};
        }
        if (hd) {
            for (auto key:{"upperLevel","lowerLevel","serialLevel2"}) number(key,"V",-300,300);
            number("upperTime","s",33e-9,10);
            number("serialBaud","",1,20000000,true);
            const auto& bus=candidate.at("serialProtocol");
            fields["serialCondition"].choices=sds::triggerConditions(bus);
            number("serialId","",0,bus=="LIN"?63:bus=="I2C"?127:536870911,true);
            number("serialValue","",0,255,true);
            number("edgeNumber","",1,65535,true);
        }
    }
    return fields;
}
} // namespace pv::mcp
