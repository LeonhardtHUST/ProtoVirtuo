#pragma once
#include "bench.h"
#include "sds_decode.h"
#include <tuple>

namespace sds {
// EN01A §16. Sample the input nodes before display reduction. Keep incomplete
// transactions across simulator slices, resetting only when acquisition changes.
struct SerialConfig {
    std::string protocol, condition;
    int second=1,cs=2,baud=9600,id=0,data=0;
    double level2=1.5;
    bool activeHigh=false;
    SerialConfig()=default;
    explicit SerialConfig(const Props& p) {
        auto get=[&](const std::string& key) {
            auto it=p.find(key);
            return it==p.end()?std::string{}:it->second;
        };
        if (get("triggerType")!="Serial") return;
        protocol=get("serialProtocol");
        condition=get("serialCondition");
        auto channel=[&](const char* name) {
            std::string ch=get(name);
            return ch=="CH4"?3:ch=="CH3"?2:ch=="CH2"?1:0;
        };
        second=channel("serialSecond");
        cs=channel("serialCS");
        activeHigh=get("serialPolarity")=="High";
        baud=int(bench::setting(p,"serialBaud",9600,1,20000000));
        id=int(bench::setting(p,"serialId",0,0,protocol=="LIN"?63:protocol=="I2C"?127:536870911));
        data=int(bench::setting(p,"serialValue",0,0,255));
        level2=bench::setting(p,"serialLevel2",1.5,-300,300);
    }
    auto key() const {return std::tie(protocol,condition,second,cs,baud,id,data,level2,activeHigh);}
};

struct SerialTrigger {
    SerialConfig cfg;
    bool previous=false,prevData=false,active=false,first=true;
    int bits=0,word=0,bytes=0;
    double start=0;
    std::vector<bool> stream;
    int idle=0, low=0;
    double recessiveSince=-1;

    void reset() {
        first=true; active=false; bits=word=bytes=idle=low=0;
        recessiveSince=-1;
        stream.clear();
    }
    double event(double t0,double t1,double a,double b,double level,bool falling,
                 const std::array<float,4>& inputs) {
        const auto& mode=cfg.condition;
        const bool line=b>=level, data=inputs[cfg.second]>=cfg.level2;
        bool old=first?a>=level:previous, oldData=first?data:prevData;
        previous=line; prevData=data; first=false;
        const double at=old==line || a==b?t1:std::clamp(t0+(t1-t0)*(level-a)/(b-a),t0,t1);
        if (cfg.protocol=="I2C") {
            if (old && line && oldData!=data) {
                bool restart=active && !data;
                active=!data; bits=word=bytes=0;
                if ((data && mode=="Stop") || (!data && mode=="Start") ||
                    (restart && mode=="Restart")) return t1;
            } else if (active && !old && line) {
                if (bits<8) { word=word*2+data; ++bits; }
                else {
                    bool match=(mode=="No Ack" && data) ||
                        (mode=="Address" && !bytes && (word>>1)==cfg.id) ||
                        (mode=="Data" && bytes==1 && word==cfg.data);
                    bits=word=0; ++bytes;
                    if (match) return at;
                }
            }
        } else if (cfg.protocol=="SPI") {
            if ((inputs[cfg.cs]>=cfg.level2)!=cfg.activeHigh) bits=word=0;
            else if (old!=line && old==falling) {
                word=word*2+data;
                if (++bits==8) {
                    bool match=word==cfg.data;
                    word=bits=0;
                    if (mode=="Data" && match) return at;
                }
            }
        } else if (cfg.protocol=="UART") {
            if ((t1-t0)*cfg.baud>.501) {active=false; return -1;}
            if (!active && old && !line) {
                active=true; start=at; bits=word=0;

            }
            if (!active) return -1;
            double sample=start+(bits+.5)/cfg.baud;
            if (t1<sample) return -1;
            bool mark=a+(b-a)*(sample-t0)/(t1-t0)>=level;
            if (!bits && mark) active=false;
            else if (!bits && mode=="Start") { ++bits; return sample; }
            else if (bits==9) {
                active=false;
                if (mode=="Error"?!mark:mark && (mode=="Stop" || (mode=="Data" && word==cfg.data)))
                    return sample;
            } else if (bits>0 && mark) word|=1<<(bits-1);
            ++bits;
        } else if (cfg.protocol=="CAN" || cfg.protocol=="LIN") {
            return framed(t0,t1,a,b,level,at,old,line);
        }
        return -1;
    }

    // Compress a candidate CAN or LIN frame to eight comparator observations
    // per bit. A complete frame is validated with the same parser as Decode.
    double framed(double t0,double t1,double a,double b,double level,double at,bool old,bool line) {
        const bool can=cfg.protocol=="CAN";
        if ((t1-t0)*cfg.baud>.501) { active=false; return -1; }
        // Do not arm on a transition in the middle of CAN arbitration.
        bool ready=true;
        if (can) {
            if (!old && recessiveSince<0) recessiveSince=t0;
            ready=recessiveSince>=0 && (at-recessiveSince)*cfg.baud>=7;
            if (line) recessiveSince=-1;
        }
        if (!active) {
            if (!ready || old==line || line!=can) return -1;
            start=at; active=true; idle=low=0;
            stream.assign(1,true);
            if (can && cfg.condition=="Start") return at;
        }
        const double unit=1./cfg.baud;
        while (active) {
            double sample=start+(stream.size()-.5)*unit/8;
            if (sample>t1) break;
            bool high=a+(b-a)*(sample-t0)/(t1-t0)>=level;
            bool recessive=can?!high:high;
            stream.push_back(recessive);
            idle=recessive?idle+1:0;
            low=recessive?0:low+1;
            if (stream.size()>2048) { active=false; break; }
            // A LIN payload byte can look like a valid checksum. Wait for
            // inter-frame idle or the next break before testing the checksum.
            const bool nextBreak=!can && low==100 && stream.size()>420;
            if (can ? (idle<60 || idle%4) : (!nextBreak && idle!=80)) continue;
            Samples x(stream.size());
            for (size_t i=0;i<x.size();++i) x[i]=float(i)/8;
            auto frames=can?canFrames(x,stream,1,0):linFrames(x,stream,1,0);
            if (nextBreak) {
                start=sample-(low-.5)*unit/8;
                stream.assign(low+1,false);
                stream.front()=true;
            } else if (!frames.empty() || idle>=80) active=false;
            if (frames.empty()) continue;
            const auto& f=frames.back();
            if (cfg.condition=="Error") return f.error.empty()?-1:sample;
            if (!f.error.empty() || f.address!=cfg.id) return -1;
            if (cfg.condition=="Remote") return f.remote?sample:-1;
            if (f.remote) return -1;
            if (cfg.condition=="ID" || (cfg.condition=="ID + Data" && !f.data.empty() &&
                                       f.data.front()==cfg.data)) return sample;
        }
        return -1;
    }
};
}
