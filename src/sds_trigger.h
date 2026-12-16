#pragma once
#include "bench.h"
#include <tuple>

namespace sds {
// SDS800X HD user manual EN01A, sections 15.5.3 and 15.5.6–9, 15.5.12.
// Work on consecutive solver samples before display sampling and persistence.
struct Trigger {
    std::string type, limit;
    double low=0, high=0, width=0, upperTime=0;
    bool state=false;
    int nth=0;
    double started=-1, last=-1;
    int count=-1; // Nth Edge waits for a full idle interval before counting.

    Trigger() = default;
    explicit Trigger(const Props& p) {
        auto value=[&](const char* key) {
            auto it=p.find(key);
            return it==p.end()?std::string{}:it->second;
        };
        type=value("triggerType");
        if (type=="Edge" || type=="Pulse") { type.clear(); return; }
        low=bench::setting(p,"lowerLevel",-.5,-300,300);
        high=bench::setting(p,"upperLevel",.5,-300,300);
        width=bench::pulseWidth(p);
        upperTime=bench::setting(p,"upperTime",.002,33e-9,10);
        state=value("dropout")=="State";
        limit=value("timeLimit");
        nth=int(bench::setting(p,"edgeNumber",3,1,65535));
    }
    auto config() const { return std::tie(type,limit,low,high,width,upperTime,state,nth); }
    void reset() { started=last=-1; count=-1; }
    bool matches(double duration) const {
        if (limit=="<=") return duration<=width;
        if (limit==">=") return duration>=width;
        if (upperTime<width) return false;
        const bool inside=duration>=width && duration<=upperTime;
        return limit=="Inside"?inside:!inside;
    }
    double event(double t0,double a,double t1,double b,double level,bool falling) {
        auto cross=[&](double v,bool down) {
            if (!(down?a>v && b<=v:a<v && b>=v)) return -1.;
            return t0+(t1-t0)*(v-a)/(b-a);
        };
        if (type=="Slope" || type=="Window" || type=="Runt") {
            if (low>=high) return -1;
            if (type=="Window") return std::max(cross(high,false),cross(low,true));
            const double near=falling?high:low, far=falling?low:high;
            double enter=cross(near,falling);
            if (enter>=0) started=enter;
            if (started<0) return -1;
            double exit=cross(far,falling);
            double back=cross(near,!falling);
            if (exit>=0 || back>=0) {
                double duration=exit-started;
                started=-1;
                if (type=="Runt") return back;
                if (exit>=0 && matches(duration)) return exit;
            }
            return -1;
        }
        const double edge=cross(level,falling);
        if (type=="Dropout") {
            // A missing edge is itself the event. It need not be followed by a sample transition.
            double end=state?cross(level,!falling):edge;
            if (started>=0 && started+width <= (end>=0?end:t1)) {
                double at=started+width;
                started=edge;
                return at;
            }
            if (end>=0) started=-1;
            if (edge>=0) started=edge;
        } else if (type=="Interval" && edge>=0) {
            double previous=last;
            last=edge;
            if (previous>=0 && matches(edge-previous)) return edge;
        } else if (type=="Nth Edge") {
            if (started<0) started=t0;
            double any=std::max(edge,cross(level,!falling));
            if (any>=0) {
                if (any-(last<0?started:last)>width) count=0;
                if (edge>=0 && count>=0 && count<nth) ++count;
                last=any;
                if (edge>=0 && count==nth) {
                    count=-1;
                    return edge;
                }
            }
        }
        return -1;
    }
};
}
