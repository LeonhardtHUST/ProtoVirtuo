#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace sds {
inline std::vector<std::string> triggerConditions(const std::string& p) {
    if (p=="I2C") return {"Start","Stop","Restart","No Ack","Address","Data"};
    if (p=="SPI") return {"Data"};
    if (p=="CAN") return {"Start","ID","Remote","ID + Data","Error"};
    if (p=="LIN") return {"ID","ID + Data","Error"};
    return {"Start","Stop","Data","Error"};
}

// SDS800X HD User Manual EN01A, sections 16.1–16.6.
// Sources use zero-based scope channels. Frame positions share scopeX's
// normalized time axis so traces and trigger-relative labels use one origin.
struct Decode {
    std::string protocol="UART";
    int source=0, second=1, baud=9600, bits=8;
    double threshold=1.5, threshold2=1.5, stop=1;
    std::string parity="None";
    bool idleHigh=true, msb=false, includeRW=false;
    // SPI uses CLK, MOSI, MISO, CS in threshold order. A disabled data
    // input is -1. CAN uses CAN_H and optionally CAN_L, LIN uses source.
    int miso=-1, cs=2;
    double threshold3=1.5, threshold4=1.5, timeout=4.5e-6;
    bool falling=false;
    std::string csType="Active Low";
};
struct Frame {
    double start=0,end=0;
    int channel=0,address=-1;
    bool read=false;
    std::vector<int> data;
    std::vector<bool> ack;
    std::string error;
    bool extended=false, remote=false;
    int length=0, crc=-1, checksum=-1;
    std::vector<uint32_t> words;
};
using Samples=std::vector<float>;

// CAN and LIN sample at the center of each bit relative to a detected edge.
// Do not extrapolate outside the visible record or across large gaps.
struct BitReader {
    const Samples& x;
    const std::vector<bool>& high;
    double start, unit;
    size_t index;
    bool valid=true;
    bool at(double bit) {
        double t=start+bit*unit;
        while (index+1<x.size() && x[index]<t) ++index;
        if (x[index]<t || x[index]-x[index-1]>.501*unit) valid=false;
        return high[t-x[index-1]<x[index]-t?index-1:index];
    }
};

inline std::vector<Frame> canFrames(const Samples& x,const std::vector<bool>& recessive,double unit,int channel) {
    std::vector<Frame> out;
    double lastDominant=-1;
    for (size_t i=1;i<x.size();++i) {
        if (recessive[i]) continue;
        double gap=x[i]-lastDominant;
        lastDominant=x[i];
        if (!recessive[i-1] || (gap<3*unit && i>1 && x[i]>3*unit)) continue;
        Frame f;
        f.channel=channel;
        f.start=(double(x[i])+x[i-1])/2;
        BitReader bits{x,recessive,f.start,unit,i};
        int pos=0, run=0, crc=0;
        bool previous=false, stuffError=false;
        auto raw=[&](){return bits.at((pos++)+.5);};
        auto stuff=[&](){
            if (run!=5) return;
            if (raw()==previous) stuffError=true;
            previous=!previous;
            run=1;
        };
        auto take=[&](int count,bool covered=true) {
            int value=0;
            while (count--) {
                stuff();
                bool b=raw();
                run=b==previous?run+1:1;
                previous=b;
                value=(value<<1)|int(b);
                if (covered) {
                    bool feedback=bool(crc&0x4000)!=b;
                    crc=(crc<<1)&0x7fff;
                    if (feedback) crc^=0x4599;
                }
            }
            return value;
        };
        if (take(1)) continue;
        f.address=take(11);
        bool rtr=take(1);
        f.extended=take(1);
        if (f.extended) {
            if (!rtr) continue; // substitute remote request
            f.address=(f.address<<18)|take(18);
            f.remote=take(1);
            if (take(1)) continue; // Classical CAN only
        } else f.remote=rtr;
        if (take(1)) continue;
        f.length=take(4);
        if (!f.remote) for (int j=0;j<std::min(8,f.length);++j) f.data.push_back(take(8));
        f.crc=take(15,false);
        stuff();
        bool delimiter=raw();
        f.ack.push_back(!raw());
        bool ackDelimiter=raw();
        int eof=0;
        for (int j=0;j<7;++j) eof+=raw();
        if (!bits.valid) continue;
        if (stuffError) f.error="Stuff";
        else if (!delimiter || !ackDelimiter || eof!=7) f.error="Form";
        else if (crc!=f.crc) f.error="CRC";
        f.end=std::min(double(x.back()),f.start+pos*unit);
        out.push_back(std::move(f));
        i=bits.index-1;
        lastDominant=x[i]-7*unit;
    }
    return out;
}

inline std::vector<Frame> linFrames(const Samples& x,const std::vector<bool>& high,double unit,int channel) {
    std::vector<Frame> out;
    Frame f;
    std::vector<int> bytes;
    auto finish=[&](){
        if (bytes.size()<4 || bytes.size()>11 || bytes[0]!=0x55) return;
        int pid=bytes[1];
        f.channel=channel;
        f.address=pid&63;
        f.checksum=bytes.back();
        f.data.assign(bytes.begin()+2,bytes.end()-1);
        f.length=int(f.data.size());
        auto bit=[&](int i){return (pid>>i)&1;};
        if (bit(6)!=(bit(0)^bit(1)^bit(2)^bit(4)) || bit(7)!=(1^bit(1)^bit(3)^bit(4)^bit(5)))
            f.error="ID Parity";
        auto sum=[&](int value){
            for (int b:f.data) {
                value+=b;
                if (value>255) value-=255;
            }
            return value^255;
        };
        bool diagnostic=f.address==60 || f.address==61;
        if (sum(0)!=f.checksum && (diagnostic || sum(pid)!=f.checksum))
            f.error+=f.error.empty()?"Checksum":" / Checksum";
        out.push_back(std::move(f));
    };
    bool active=false;
    for (size_t i=1;i<x.size();++i) {
        if (high[i] || !high[i-1]) continue;
        double edge=(double(x[i])+x[i-1])/2;
        size_t rise=i;
        while (rise<x.size() && !high[rise]) ++rise;
        if (rise==x.size()) break;
        double low=(double(x[rise])+x[rise-1])/2-edge;
        if (low>=12.5*unit) {
            finish(); bytes.clear(); f={}; f.start=edge; active=true;
            i=rise;
            continue;
        }
        if (!active) continue;
        BitReader bits{x,high,edge,unit,i};
        if (bits.at(.5)) continue;
        int byte=0;
        for (int b=0;b<8;++b) byte|=int(bits.at(b+1.5))<<b;
        if (!bits.at(9.5) || !bits.valid) {active=false;bytes.clear();continue;}
        bytes.push_back(byte);
        f.end=std::min(double(x.back()),edge+10*unit);
        i=bits.index-1;
        if (bytes.size()==11) active=false;
    }
    finish();
    return out;
}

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
    if (cfg.protocol=="CAN" || cfg.protocol=="LIN") {
        if (!valid(cfg.source) || cfg.baud<=0) return out;
        bool can=cfg.protocol=="CAN";
        if (can && cfg.second!=-1 && (cfg.second==cfg.source || !valid(cfg.second))) return out;
        std::vector<bool> high(x.size());
        for (size_t i=0;i<x.size();++i) {
            bool level=y[cfg.source][i]>=cfg.threshold;
            high[i]=can ? !level || (cfg.second>=0 && y[cfg.second][i]>=cfg.threshold2) : level;
        }
        double unit=1/(span*cfg.baud);
        return can?canFrames(x,high,unit,cfg.source):linFrames(x,high,unit,cfg.source);
    }
    if (cfg.protocol=="SPI") {
        bool timed=cfg.csType=="Clock Timeout";
        bool positive=cfg.csType=="Active High";
        if (!valid(cfg.source) || cfg.bits<4 || cfg.bits>32 ||
            (timed && !(cfg.timeout>0)) ||
            (!timed && ((!positive && cfg.csType!="Active Low") || !valid(cfg.cs) || cfg.cs==cfg.source))) return out;
        auto signal=[&](int ch,double threshold) {
            if (!valid(ch) || ch==cfg.source || (!timed && ch==cfg.cs)) return;
            Frame f;
            uint32_t word=0;
            int count=0;
            double last=x.front();
            bool active=false;
            auto finish=[&](double end) {
                if (!f.words.empty()) {
                    f.end=end;
                    f.channel=ch;
                    f.length=int(f.words.size());
                    if (count) f.error="Incomplete word";
                    out.push_back(std::move(f));
                }
                active=false; f={}; count=0; word=0;
            };
            for (size_t i=1;i<x.size();++i) {
                if (!timed) {
                    bool cs=y[cfg.cs][i]>=cfg.threshold4;
                    if (cs!=(y[cfg.cs][i-1]>=cfg.threshold4)) {
                        double t=crossing(cfg.cs,i,cfg.threshold4);
                        if (cs==positive) {active=true; f.start=t;}
                        else finish(t);
                    }
                }
                bool clk=y[cfg.source][i]>=cfg.threshold;
                if (clk==(y[cfg.source][i-1]>=cfg.threshold)) continue;
                double edge=crossing(cfg.source,i,cfg.threshold);
                if (timed && (edge-last)*span>=cfg.timeout) {
                    finish(last);
                    active=true; f.start=edge;
                }
                last=edge;
                if (!active || clk==cfg.falling) continue;
                if (y[ch][i]>=threshold) word|=uint32_t(1)<<(cfg.msb?cfg.bits-1-count:count);
                if (++count==cfg.bits) {f.words.push_back(word);count=0;word=0;}
            }
            finish(timed?last:x.back());
        };
        signal(cfg.second,cfg.threshold2);
        if (cfg.miso!=cfg.second) signal(cfg.miso,cfg.threshold3);
        std::stable_sort(out.begin(),out.end(),[](auto& a,auto& b){return a.start<b.start;});
        return out;
    }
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
