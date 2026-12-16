#include "app.h"
#include "i18n.h"
#include <cstdio>

// The acquisition state belongs to Simulator. Closing this panel must not
// restart a stopped or armed scope, or pause other instruments on the bench.
#include "bench.h"

namespace {
struct ScopeReading {
    double low = 0, high = 0, mean = 0, hz = 0;
    void measure(const std::vector<float>& y, const std::vector<float>& x, double span) {
        if (y.empty()) return;
        auto extremes = std::minmax_element(y.begin(),y.end());
        low = *extremes.first;
        high = *extremes.second;
        for (auto v : y) mean += v/y.size();
        if (high-low < 1e-6) return;
        double mid = (low+high)/2, first = 0, last = 0;
        for (int slope : {1,-1}) {
            int edges = 0;
            for (size_t j=1;j<y.size();++j) {
                if (slope*(y[j-1]-mid)>=0 || slope*(y[j]-mid)<0) continue;
                last = x[j-1] + (x[j]-x[j-1])*(mid-y[j-1])/(y[j]-y[j-1]);
                if (!edges++) first = last;
            }
            if (edges >= 2 && last > first) {
                hz = (edges-1)/((last-first)*span);
                break;
            }
        }
    }
};

double scopeStep(double value, int direction, double low, double high) {
    double result = direction > 0 ? high : low;
    for (double base=1e-9;base<=100;base*=10) {
        for (int m : {1,2,5}) {
            double tick = m*base;
            if (direction > 0 && tick > value*1.00001) result = std::min(tick,result);
            if (direction < 0 && tick < value*.99999) result = std::max(tick,result);
        }
    }
    return std::clamp(result,low,high);
}
}

void App::openScope(int pid) {
    struct Controls {
        int knob = -1;
        float lastY = 0;
        bool autoset = false, autorange = false;
        Uint64 nextRange = 0;
        bool moved = false;
    };
    auto controls = std::make_shared<Controls>();
    ui.openSheet("tbs1052b","Tektronix   TBS1052B     /     50 MHz",940,570,[this,pid,controls](Rect body) {
        const auto* p = doc.part(pid);
        if (!p || p->type != "tbs1052b" || readOnly) { ui.closeSheet(); return; }
        auto& state = *controls;
        auto props = p->effectiveProps();
        float s = std::min({ui.s,body.w/904,body.h/498});
        auto box = [&](float x,float y,float w,float h) { return Rect(body.x+x*s,body.y+y*s,w*s,h*s); };
        auto text = [&](float x,float y,const std::string& msg,int size,uint32_t color,int align=0) {
            g.text(box(x,y,0,0).center(),msg,size*s,color,align,FONT_MONO);
        };
        auto key = [&](float x,float y,float width,const std::string& label,bool selected=false,bool enabled=true) {
            return ui.button("tek"+std::to_string((int)x)+"-"+std::to_string((int)y),box(x,y,width,34),label,BTN_NORMAL,selected,enabled);
        };
        using Mode = Simulator::Acquisition;
        auto mode = simulator.acquisition(pid);
        bool stopped = !simOn || mode==Mode::Stop;
        double span = 10*bench::timeDiv(props);
        double level = bench::setting(props,"level",0,-300,300);
        const uint32_t colors[] = {rgba(255,212,69),rgba(71,218,246)};
        const auto white = rgba(228,238,245);
        g.fillRoundRect(box(0,0,536,494),10*s,rgba(12,24,34));
        text(18,22,stopped ? "STOP" : mode==Mode::Single ? "SINGLE" : "RUN",15,
             stopped ? rgba(252,129,118) : rgba(108,233,167));
        text(136,22,formatSI(span/10,"s")+"/div",14,white);
        text(515,22,props["trigger"]+"  "+props["slope"]+"  "+formatSI(level,"V"),13,white,2);
        Rect grid = box(18,46,500,340);
        for (int j=0;j<=10;++j)
            g.line({grid.x+j*50*s,grid.y},{grid.x+j*50*s,grid.b()},s,j==5?rgba(133,155,171):rgba(53,76,93));
        for (int j=0;j<=8;++j)
            g.line({grid.x,grid.y+j*42.5f*s},{grid.r(),grid.y+j*42.5f*s},s,j==4?rgba(133,155,171):rgba(53,76,93));
        ScopeReading readings[2];
        auto trace = sim.scope.find(pid);
        for (int k=0;k<2;++k) {
            if (props[k?"display2":"display1"]=="Off" && !state.autoset) continue;
            float scale = (float)bench::voltsDiv(props,k);
            std::string row = "CH"+std::to_string(k+1)+"  "+formatSI(scale,"V")+"/div";
            if (simOn && trace!=sim.scope.end() && !trace->second[k].empty()) {
                const auto& volts = trace->second[k];
                const auto& x = sim.scopeX.at(pid);
                auto& r = readings[k];
                r.measure(volts,x,span);
                std::vector<Vec2> line;
                float shift = (float)bench::position(props,k);
                for (size_t i=0;i<volts.size();++i)
                    line.emplace_back(grid.x+x[i]*grid.w,grid.center().y-(volts[i]/scale+shift)*grid.h/8);
                g.pushClip(grid);
                if (line.size()>1) g.polyline(line,1.8f*s,colors[k]);
                g.popClip();
                row += "   "+formatSI(r.high-r.low,"Vpp")+"   Avg "+formatSI(r.mean,"V");
                if (r.hz>0) row += "   "+formatSI(r.hz,"Hz");
            } else row += "   --";
            text(18,420+39*k,row,14,colors[k]);
        }
        // V4.06 sm_CMD_TRIG_SETLEVEL50 rejects stopped acquisitions
        // and scan mode. At slow Auto time bases the scope rolls instead.
        int source = props["trigger"]=="CH2";
        bool canSetMidpoint = !stopped && span<1.0 && props["trigger"]!="Free" &&
                              trace!=sim.scope.end() && !trace->second[source].empty();
        auto setMidpoint = [&]() {
            if (!canSetMidpoint) return;
            const auto& y = trace->second[source];
            auto endpoints = std::minmax_element(y.begin(), y.end());
            setPartProp(pid,"level",formatSI((*endpoints.first + *endpoints.second)/2,"V"));
        };
        if (key(554,0,112,"RUN/STOP",!stopped)) {
            if (!simOn) toggleSim();
            simulator.acquire(pid,stopped ? Mode::Run : Mode::Stop);
        }
        if (key(672,0,105,"Single",mode==Mode::Single)) {
            if (!simOn) toggleSim();
            state.autorange = false;
            simulator.acquire(pid,Mode::Single);
        }
        if (key(783,0,118,state.autorange?"Autorange":"Autoset",state.autorange)) {
            if (SDL_GetTicks() - in.pressTime > 1500) state.autorange = !state.autorange;
            if (!simOn) toggleSim();
            state.autoset = true;
        } else if ((state.autoset || (state.autorange && !stopped && SDL_GetTicks() >= state.nextRange))
                   && simOn && trace!=sim.scope.end()) {
            state.nextRange = SDL_GetTicks()+600;
            state.autoset = false;
            Props next{{"pos1","0"},{"pos2","0"},{"slope","Rising"},{"couple1","DC"},{"couple2","DC"}};
            double lowest = 0;
            for (int k=0;k<2;++k) {
                auto& r = readings[k];
                double peak = std::max(std::fabs(r.high),std::fabs(r.low));
                if (peak>0) next[k?"scale2":"scale1"] = formatSI(scopeStep(peak/3.6,1,.002,5),"V");
                if (r.hz>0 && (!lowest || r.hz<lowest)) {
                    lowest = r.hz;
                    next["trigger"] = k?"CH2":"CH1";
                    next["level"] = formatSI((r.high+r.low)/2,"V");
                    next["timeDiv"] = formatSI(scopeStep(.2/r.hz,1,5e-9,50),"s");
                }
                next[k?"display2":"display1"] = trace->second[k].empty() ? "Off" : "On";
            }
            setPartProps(pid,next);
            if (mode!=Mode::Run) simulator.acquire(pid,Mode::Run);
        }
        auto knob = [&](int id,float x,float y,const std::string& caption,double value,const char* unit) {
            Rect hit = box(x-36,y-36,72,72);
            Vec2 c = hit.center();
            int step = 0;
            if (ui.hotRect(hit)) {
                if (in.pressed) { state.knob=id; state.lastY=in.mouse.y; state.moved=false; }
                if (in.wheelY) step = in.wheelY>0?1:-1;
            }
            if (in.released && id==3 && state.knob==id && !state.moved && hit.contains(in.mouse)) {
                setMidpoint();
            }
            if (!in.down && state.knob==id) state.knob=-1;
            if (state.knob==id && std::abs(in.mouse.y-state.lastY)>8*s) {
                state.moved = true;
                step = in.mouse.y<state.lastY?1:-1;
                state.lastY=in.mouse.y;
            }
            text(x,y-49,caption,12,ui.th.textDim,1);
            g.fillCircle(c,34*s,ui.th.border);
            g.fillCircle(c,30*s,ui.th.panel2);
            g.strokeCircle(c,28*s,2*s,state.knob==id ? ui.th.accent : ui.th.textDim);
            double a = (id==3?value:std::log10(value))*1.9;
            g.line(c,c+Vec2((float)std::sin(a),-(float)std::cos(a))*24*s,4*s,ui.th.text);
            if (key(x-77,y-17,36,"−")) step=-1;
            if (key(x+41,y-17,36,"+")) step=1;
            text(x,y+49,formatSI(value,unit),14,ui.th.text,1);
            if (step) state.autorange=false;
            return step;
        };
        for (int k=0;k<2;++k) {
            float x = 635+183*k;
            auto show = k?"display2":"display1", coupling = k?"couple2":"couple1", pos = k?"pos2":"pos1";
            bool visible = props[show]!="Off";
            if (key(x-76,53,75,k?"CH2":"CH1",visible)) setPartProp(pid,show,visible?"Off":"On");
            if (key(x+4,53,72,props[coupling]))
                setPartProp(pid,coupling,props[coupling]=="DC"?"AC":props[coupling]=="AC"?"GND":"DC");
            double v = bench::voltsDiv(props,k);
            int step = knob(k,x,155,"VOLTS / DIV",v,"V");
            if (step) setPartProp(pid,k?"scale2":"scale1",formatSI(scopeStep(v,step,.002,5),"V"));
            double shift = bench::position(props,k);
            if (key(x-76,225,42,"↓")) setPartProp(pid,pos,num(std::max(-4.,shift-.25),2));
            if (key(x-30,225,60,"0 V")) setPartProp(pid,pos,"0");
            if (key(x+34,225,42,"↑")) setPartProp(pid,pos,num(std::min(4.,shift+.25),2));
        }
        int step = knob(2,635,334,"SEC / DIV",span/10,"s");
        if (step) setPartProp(pid,"timeDiv",formatSI(scopeStep(span/10,step,5e-9,50),"s"));
        step = knob(3,818,334,"TRIGGER LEVEL",level,"V");
        if (step) setPartProp(pid,"level",formatSI(std::clamp(level+step*.1*bench::voltsDiv(props,props["trigger"]=="CH2"),-300.,300.),"V"));
        if (key(554,410,165,"Source   "+props["trigger"]))
            setPartProp(pid,"trigger",props["trigger"]=="CH1"?"CH2":props["trigger"]=="CH2"?"Free":"CH1");
        if (key(733,410,168,props["slope"]))
            setPartProp(pid,"slope",props["slope"]=="Rising"?"Falling":"Rising");
        if (key(554,455,95,"50%",false,canSetMidpoint)) setMidpoint();
        if (key(655,455,112,"Force Trig") && !stopped) simulator.forceTrigger(pid);
        if (key(773,455,128,"Default Setup")) {
            auto defaults = mergedProps("tbs1052b",{});
            defaults["timeDiv"] = "500us";
            defaults["display2"] = "Off";
            setPartProps(pid,defaults);
            if (!simOn) toggleSim();
            state = Controls();
            simulator.acquire(pid,Mode::Run);
        }
    });
}
