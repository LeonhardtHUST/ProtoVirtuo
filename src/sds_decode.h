#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace sds {
// SDS800X HD User Manual EN01A, sections 16.1, 16.2 and 16.4.
// Sources are zero-based RX/TX or SCL/SDA. Frame positions share scopeX's
// normalized time axis so traces and trigger-relative labels use one origin.
struct Decode {
    std::string protocol="UART";
    int source=0, second=1, baud=9600, bits=8;
    double threshold=1.5, threshold2=1.5, stop=1;
    std::string parity="None";
    bool idleHigh=true, msb=false, includeRW=false;
};
struct Frame {
    double start=0,end=0;
    int channel=0,address=-1;
    bool read=false;
    std::vector<int> data;
    std::vector<bool> ack;
    std::string error;
};
using Samples=std::vector<float>;

inline std::vector<Frame> decode(const Samples& x,const std::array<Samples,4>& y,double span,const Decode& cfg) {
    std::vector<Frame> out;
    if (x.size()<2 || !std::isfinite(span) || span<=0) return out;
    for (size_t i=0;i<x.size();++i)
        if (!std::isfinite(x[i]) || (i && x[i]<=x[i-1])) return out;
    auto valid=[&](int k) {
        return k>=0 && k<4 && y[k].size()==x.size() &&
               std::all_of(y[k].begin(),y[k].end(),[](float value){return std::isfinite(value);});
    };
    auto crossing=[&](int k,size_t i,double level) {
        return x[i-1]+(x[i]-x[i-1])*(level-y[k][i-1])/(y[k][i]-y[k][i-1]);
    };
    if (cfg.protocol=="UART") {
        if (cfg.baud<=0 || cfg.bits<5 || cfg.bits>8 ||
            (cfg.stop!=1 && cfg.stop!=1.5 && cfg.stop!=2)) return out;
        bool parity=cfg.parity!="None";
        if (parity && cfg.parity!="Even" && cfg.parity!="Odd" && cfg.parity!="Space" && cfg.parity!="Mark") return out;
        double bit=1/(span*cfg.baud);
        auto uart=[&](int k,double threshold) {
            if (!valid(k)) return;
            const auto& v=y[k];
            auto mark=[&](double value){return (value>=threshold)==cfg.idleHigh;};
            double next=x.front();
            for (size_t i=1;i<x.size();++i) {
                if (!mark(v[i-1]) || mark(v[i])) continue;
                double start=crossing(k,i,threshold);
                if (start<next) continue;
                int stopAt=1+cfg.bits+parity;
                // Require the centre of the final stop interval. A trace ending
                // half a sample before the nominal bit boundary is still usable.
                if (start+(stopAt+cfg.stop-.5)*bit>x.back()) break;
                size_t j=i;
                bool sparse=false;
                auto sample=[&](double at) {
                    double t=start+at*bit;
                    while (j+1<x.size() && x[j]<t) ++j;
                    double dx=x[j]-x[j-1];
                    if (dx>.501*bit) sparse=true;
                    return mark(v[j-1]+(v[j]-v[j-1])*(t-x[j-1])/dx);
                };
                if (sample(.5) || sparse) continue;
                int value=0, ones=0;
                for (int b=0;b<cfg.bits;++b) {
                    bool high=sample(1.5+b);
                    ones+=high;
                    if (high) value|=1<<(cfg.msb?cfg.bits-1-b:b);
                }
                Frame f;
                f.start=start;
                f.end=std::min(double(x.back()),start+(stopAt+cfg.stop)*bit);
                f.channel=k;
                f.data.push_back(value);
                if (parity) {
                    bool expected=cfg.parity=="Mark" || (cfg.parity=="Even" && ones%2) ||
                                  (cfg.parity=="Odd" && ones%2==0);
                    if (sample(stopAt-.5)!=expected) f.error="Parity";
                }
                bool stopOK=sample(stopAt+.5);
                if (cfg.stop>1 && !sample(stopAt+cfg.stop-.5)) stopOK=false;
                if (sparse) continue;
                if (!stopOK) f.error+=f.error.empty()?"Framing":" / Framing";
                next=start+(stopAt+cfg.stop-.25)*bit;
                out.push_back(std::move(f));
            }
        };
        uart(cfg.source,cfg.threshold);
        if (cfg.second!=cfg.source) uart(cfg.second,cfg.threshold2);
        std::stable_sort(out.begin(),out.end(),[](auto& a,auto& b){return a.start<b.start;});
    } else if (cfg.protocol=="I2C" && cfg.source!=cfg.second && valid(cfg.source) && valid(cfg.second)) {
        const auto& clock=y[cfg.source];
        const auto& data=y[cfg.second];
        Frame f;
        bool active=false, tenBit=false;
        int count=0, value=0, latched=-1;
        auto finish=[&](double t) {
            if (active && f.address>=0 && !tenBit) {
                f.end=t;
                if (cfg.includeRW) f.address=(f.address<<1)|int(f.read);
                out.push_back(std::move(f));
            }
            active=false;
        };
        for (size_t i=1;i<x.size();++i) {
            bool scl=clock[i]>=cfg.threshold, prev=clock[i-1]>=cfg.threshold;
            bool sda=data[i]>=cfg.threshold2;
            if (scl && prev && sda!=(data[i-1]>=cfg.threshold2)) {
                double t=crossing(cfg.second,i,cfg.threshold2);
                finish(t);
                if (sda) { latched=-1; continue; }
                f={}; f.start=t; f.channel=cfg.source;
                active=true; tenBit=false; count=value=0;
            } else if (active && !prev && scl) {
                if (count<8) { value=(value<<1)|int(sda); ++count; continue; }
                if (f.address<0) {
                    f.read=value&1;
                    f.address=value>>1;
                    f.ack.push_back(!sda);
                    if ((value&0xf8)==0xf0) {
                        int high=(value&6)<<7;
                        if (f.read && latched>=0 && (latched&0x300)==high) f.address=latched;
                        else { f.address=high; tenBit=true; }
                    } else latched=-1;
                } else if (tenBit) {
                    f.address|=value;
                    latched=f.address;
                    f.ack[0]=f.ack[0] && !sda;
                    tenBit=false;
                } else {
                    f.data.push_back(value);
                    f.ack.push_back(!sda);
                }
                count=value=0;
            }
        }
        finish(x.back());
    }
    return out;
}
} // namespace sds
