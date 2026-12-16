#include "app.h"
#include "i18n.h"
#include <cstdio>

// The acquisition state belongs to Simulator. Closing this panel must not
// restart a stopped or armed scope, or pause other instruments on the bench.
#include "bench.h"

namespace {
const char* triggerName(SimResult::TriggerState state) {
    using Trigger = SimResult::TriggerState;
    switch (state) {
    case Trigger::Armed: return "Armed";
    case Trigger::Ready: return "Ready";
    case Trigger::Triggered: return "Trig'd";
    case Trigger::Auto: return "Auto";
    case Trigger::Scan: return "Scan";
    case Trigger::Stop: return "Stop";
    case Trigger::Complete: return "Complete";
    }
    return "";
}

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
        float startY = 0;
        bool autoset = false, autorange = false;
        Uint64 nextRange = 0;
        bool moved = false;
    };
    auto controls = std::make_shared<Controls>();
    ui.openInstrumentWindow(pid, "tbs1052b", "Tektronix TBS1052B / " + doc.part(pid)->label,940,570,[this,pid,controls](Rect body) {
        const auto* p = doc.part(pid);
        if (!p || p->type != "tbs1052b" || readOnly) { ui.closeInstrumentWindow(); return; }
        auto& state = *controls;
        const bool zh = i18n::lang()=="zh-CN";
        auto props = p->effectiveProps();
        float s = std::min({ui.s,body.w/904,body.h/496});
        body.x += (body.w-904*s)/2;
        body.y += (body.h-496*s)/2;
        auto box = [&](float x,float y,float w,float h) { return Rect(body.x+x*s,body.y+y*s,w*s,h*s); };
        auto text = [&](float x,float y,const std::string& msg,int size,uint32_t color,int align=0) {
            g.text(box(x,y,0,0).center(),msg,size*s,color,align,FONT_MONO);
        };
        auto key = [&](float x,float y,float width,const std::string& label,bool selected=false,bool enabled=true,
                       const std::string& hint="") {
            Rect hit = box(x,y,width,34);
            if (!hint.empty()) ui.tooltip(hit,hint);
            return ui.button("tek"+std::to_string((int)x)+"-"+std::to_string((int)y),hit,label,BTN_NORMAL,selected,enabled);
        };
        using Mode = Simulator::Acquisition;
        auto mode = simulator.acquisition(pid);
        bool stopped = !simOn || mode==Mode::Stop;
        double span = 10*bench::timeDiv(props);
        double level = bench::setting(props,"level",0,-300,300);
        const uint32_t colors[] = {rgba(255,212,69),rgba(71,218,246)};
        const auto white = rgba(228,238,245);
        int source = props["trigger"]=="CH2";
        bool free = props["trigger"]=="Free";
        bool normal = !free && props["triggerMode"]=="Normal";
        const double levelStep = .1*bench::voltsDiv(props,source);
        auto dragTicks = [&] { return (int)((state.startY-in.mouse.y)/(8*s)); };
        double previewLevel = state.knob==3 ? std::clamp(level+dragTicks()*levelStep,-300.,300.) : level;
        auto status = sim.scopeStatus.find(pid);
        bool scan = mode==Mode::Run && span>=1. && !normal;
        bool selectedAverage = props["acquire"]=="Average";
        bool peak = !selectedAverage && span>=.05 && props["acquire"]!="Sample";
        int index = bench::averageIndex(props["averages"]);
        int count = 0, target = selectedAverage && !scan ? bench::averageChoices[index] : 0;
        if (simOn && status!=sim.scopeStatus.end()) {
            if (mode==Mode::Stop) {
                peak = status->second.peak;
                target = status->second.averageTarget;
            }
            if (target==status->second.averageTarget) count = status->second.averageCount;
        }

        g.fillRoundRect(box(0,0,536,496),12*s,rgba(12,24,34));
        const auto divider = rgba(50,72,90);
        text(16,24,stopped ? "STOP" : mode==Mode::Single ? "SINGLE" : "RUN",14,
             stopped ? rgba(252,129,118) : rgba(108,233,167));
        if (simOn && status!=sim.scopeStatus.end() && status->second.trigger!=SimResult::TriggerState::Stop)
            text(72,24,triggerName(status->second.trigger),13,white);
        text(220,24,formatSI(span/10,"s")+"/div",13,white,2);
        std::string acquire = peak ? "Peak Detect" : "Sample";
        if (target) acquire = "Avg " + std::to_string(count) + "/" + std::to_string(target);
        if (key(232,7,108,acquire,peak || target,!stopped,
                zh ? "点击切换采集模式，平均模式下滚动调整次数。慢扫描暂停平均。" :
                     "Click to cycle modes. Scroll on Avg to set the count. Scan suspends averaging.")) {
            setPartProp(pid,"acquire",peak ? "Sample" : (!selectedAverage && !scan) ? "Average" :
                                       span>=.05 ? "Peak Detect" : "Sample");
        } else if (!stopped && target) {
            int steps = ui.wheelSteps("avg-count",box(232,7,108,34));
            if (steps) setPartProp(pid,"averages",std::to_string(bench::averageChoices[std::clamp(index+steps,0,3)]));
        }
        const bool pulse = props["triggerType"]=="Pulse";
        const bool negative = props["slope"]=="Falling";
        const auto width = bench::pulseWidth(props);
        if (key(348,7,78,pulse ? "Pulse" : "Edge",pulse,!free,
                zh ? "切换边沿和脉宽触发" : "Switch between edge and pulse width triggering"))
            setPartProp(pid,"triggerType",pulse?"Edge":"Pulse");
        if (pulse && !free) {
            auto op = props["pulseWhen"];
            if (key(432,7,94,op+" "+formatSI(width,"s"),true,true,
                    zh ? "点击切换比较条件，滚动调整脉宽" : "Click to change comparison. Scroll to set width."))
                setPartProp(pid,"pulseWhen",op=="="? "!=" : op=="!=" ? "<" : op=="<" ? ">" : "=");
            int ticks = ui.wheelSteps("pulse-width",box(432,7,94,34));
            if (ticks) setPartProp(pid,"pulseWidth",formatSI(std::clamp(width*std::pow(10.,ticks/40.),33e-9,10.),"s"));
        } else text(516,24,free ? "Free" : formatSI(previewLevel,"V"),13,free ? white : colors[source],2);

        Rect grid = box(20,52,496,336);
        for (int j=0;j<=10;++j) {
            float x = grid.x+j*grid.w/10;
            g.line({x,grid.y},{x,grid.b()},s,j==5?rgba(133,155,171):divider);
        }
        for (int j=0;j<=8;++j) {
            float y = grid.y+j*grid.h/8;
            g.line({grid.x,y},{grid.r(),y},s,j==4?rgba(133,155,171):divider);
        }
        // Minor division marks use the same graticule transform as the traces.
        for (int j=1;j<50;++j) if (j%5) {
            float x = grid.x+j*grid.w/50;
            g.line({x,grid.center().y-2*s},{x,grid.center().y+2*s},s,rgba(133,155,171));
        }
        for (int j=1;j<40;++j) if (j%5) {
            float y = grid.y+j*grid.h/40;
            g.line({grid.center().x-2*s,y},{grid.center().x+2*s,y},s,rgba(133,155,171));
        }
        // Ground-reference arrows share a height when both channels are
        // centred. Stagger their tips so neither channel obscures the other.
        auto referenceY = [&](int ch,double volts) {
            return grid.center().y-float(volts/bench::voltsDiv(props,ch)+bench::position(props,ch))*grid.h/8;
        };
        if (!free && !scan) {
            double delay = bench::delay(props);
            float x = grid.center().x - float(delay/span)*grid.w;
            int ticks = ui.wheelSteps("horizontal-position",grid);
            if (ticks) setPartProp(pid,"delay",formatSI(std::clamp(delay+ticks*span/100,-span/2,span/2),"s"));
            if (ui.hotRect(grid) && in.doubleClick) setPartProp(pid,"delay","0s");
            // Keep the interaction hint outside the measurement area.
            if (ui.hovered(grid)) text(20,396,zh ? "滚轮平移 / 双击归零" : "Scroll to pan / Double-click to reset",11,white);
            if (delay!=0 || ui.hovered(grid)) text(516,396,"H "+formatSI(delay,"s"),11,white,2);
            g.fillConvex({{x-5*s,grid.y-6*s},{x+5*s,grid.y-6*s},{x,grid.y+2*s}},white);
            float y = referenceY(source,previewLevel);
            float right = grid.r()+10*s;
            if (y<grid.y || y>grid.b()) {
                float edge = y<grid.y ? grid.y : grid.b(), base = edge+(y<grid.y ? 8 : -8)*s;
                g.fillConvex({{right,edge},{right-5*s,base},{right+5*s,base}},colors[source]);
            } else {
                g.fillConvex({{grid.r(),y},{right,y-5*s},{right,y+5*s}},colors[source]);
                if (state.knob==3) g.dashedLine({grid.x,y},{grid.r(),y},s,5*s,5*s,colors[source]);
            }
        }
        g.fillRect(box(20,404,496,1),divider);
        for (int x : {160,272,412}) g.fillRect(box(x,416,1,64),divider);
        std::array<SimResult::ScopeReading,2> readings{};
        auto result = sim.scopeReadings.find(pid);
        if (result!=sim.scopeReadings.end()) readings = result->second;
        auto trace = sim.scope.find(pid);
        if (normal && !stopped && trace==sim.scope.end()) {
            const char* msg = zh ? "等待触发，可按 Force Trig 强制采集" : "Waiting for trigger / Use Force Trig";
            if (status!=sim.scopeStatus.end() && status->second.trigger==SimResult::TriggerState::Triggered)
                msg = zh ? "已触发，正在完成采集" : "Triggered / Acquiring posttrigger data";
            g.fillRoundRect(box(78,202,380,36),8*s,rgba(18,37,52));
            g.text(grid.center(),msg,14*s,white,1);
        }
        for (int k=0;k<2;++k) {
            if (props[k?"display2":"display1"]=="Off" && !state.autoset) continue;
            float scale = (float)bench::voltsDiv(props,k);
            float y = 430+36*k;
            float zero = referenceY(k,0);
            float tip = grid.x-k*9*s;
            g.fillConvex({{tip,zero},{tip-7*s,zero-4*s},{tip-7*s,zero+4*s}},colors[k]);
            text(20,y,k?"CH2":"CH1",14,colors[k]);
            text(148,y,formatSI(scale,"V")+"/div",14,colors[k],2);
            if (simOn && trace!=sim.scope.end() && !trace->second[k].empty()) {
                const auto& volts = trace->second[k];
                const auto& x = sim.scopeX.at(pid);
                auto& r = readings[k];
                std::vector<Vec2> line;
                float shift = (float)bench::position(props,k);
                g.pushClip(grid);
                for (size_t i=0;i<volts.size();++i) {
                    if (i && x[i]<x[i-1]) {
                        if (line.size()>1) g.polyline(line,1.8f*s,colors[k]);
                        line.clear();
                    }
                    line.emplace_back(grid.x+x[i]*grid.w,grid.center().y-(volts[i]/scale+shift)*grid.h/8);
                }
                if (line.size()>1) g.polyline(line,1.8f*s,colors[k]);
                g.popClip();
                text(260,y,formatSI(r.high-r.low,"Vpp"),14,colors[k],2);
                text(400,y,"Avg "+formatSI(r.mean,"V"),14,colors[k],2);
                text(516,y,r.hz>0 ? formatSI(r.hz,"Hz") : "--",14,colors[k],2);
            } else {
                for (int x : {260,400,516}) text(x,y,"--",14,colors[k],2);
            }
        }
        // V4.06 sm_CMD_TRIG_SETLEVEL50 rejects stopped acquisitions
        // and scan mode. At slow Auto time bases the scope rolls instead.
        bool canSetMidpoint = !stopped && !scan && !free &&
                              trace!=sim.scope.end() && !trace->second[source].empty();
        auto setMidpoint = [&]() {
            if (!canSetMidpoint) return;
            const auto& r = readings[source];
            setPartProp(pid,"level",formatSI((r.low+r.high)/2,"V"));
        };
        if (key(556,0,112,"RUN/STOP",!stopped,true,
                zh ? "暂停或继续采集，电路保持运行" : "Freeze or resume the trace while the circuit runs")) {
            if (!simOn) toggleSim();
            simulator.acquire(pid,stopped ? Mode::Run : Mode::Stop);
        }
        if (key(676,0,100,"Single",mode==Mode::Single,true,
                zh ? "完成一次采集序列后停止" : "Arm a single acquisition and stop when complete")) {
            if (!simOn) toggleSim();
            state.autorange = false;
            simulator.acquire(pid,Mode::Single);
        }
        if (key(784,0,120,state.autorange?"Autorange":"Autoset",state.autorange,true,
                zh ? "自动设置示波器，长按 1.5 秒切换自动量程" : "Autoset the scope or hold 1.5 s to toggle Autorange")) {
            if (SDL_GetTicks() - in.pressTime > 1500) state.autorange = !state.autorange;
            if (!simOn) toggleSim();
            // A waiting Normal acquisition may have no record to analyse.
            if (normal) setPartProp(pid,"triggerMode","Auto");
            if (mode!=Mode::Run) simulator.acquire(pid,Mode::Run);
            state.autoset = true;
        } else if ((state.autoset || (state.autorange && !stopped && SDL_GetTicks() >= state.nextRange))
                   && simOn && trace!=sim.scope.end()) {
            state.nextRange = SDL_GetTicks()+600;
            state.autoset = false;
            Props next{{"pos1","0"},{"pos2","0"},{"delay","0s"},{"triggerType","Edge"},{"slope","Rising"},{"couple1","DC"},{"couple2","DC"},
                       {"triggerMode","Auto"},{"trigger",props["display1"]=="Off" && props["display2"]!="Off" ? "CH2" : "CH1"}};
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
        auto knob = [&](int id,float x,float y,const std::string& caption,double value,const char* unit,
                        const char* property,double low,double high) {
            const auto keyId = "tek.dial."+std::to_string(pid)+"."+std::to_string(id);
            Rect hit = box(x-36,y-36,72,72);
            Vec2 c = hit.center();
            const bool over = ui.hotRect(hit);
            if (over && in.pressed) {
                state.knob = id;
                state.startY = in.mouse.y;
                state.moved = false;
            }
            const bool dragging = state.knob==id;
            int ticks = 0;
            if (dragging) {
                ticks = dragTicks();
                if (ticks) state.moved = true;
                if (in.released && id==3 && !state.moved && hit.contains(in.mouse)) setMidpoint();
                if (!in.down) state.knob = -1;
            } else if (state.knob<0) ticks = ui.wheelSteps(keyId,hit);
            if (key(x-82,y-17,38,"−")) ticks = -1;
            if (key(x+44,y-17,38,"+")) ticks = 1;
            if (ticks) {
                state.autorange = false;
                if (id==3) value = std::clamp(value+ticks*levelStep,low,high);
                else {
                    int direction = ticks>0 ? 1 : -1;
                    for (int n=0;n<std::abs(ticks);++n) {
                        double next = scopeStep(value,direction,low,high);
                        if (next==value) break;
                        value = next;
                    }
                }
                // One drag creates one history entry. Preview the final
                // dial position, including a fast move on the release frame.
                if (!dragging || in.released)
                    setPartProp(pid,property,id==3 ? num(value,6)+"V" : formatSI(value,unit));
            }
            ui.tooltip(hit,id==3 ?
                (zh ? "上下拖动或滚动调节触发电平，按下设为 50%" : "Drag or scroll to set trigger level. Press for 50%.") :
                (zh ? "上下拖动或滚动调节档位，松开应用" : "Drag or scroll through the scales. Release to apply."));
            const auto hover = ui.transition(keyId,over || dragging);
            const auto rim = mixColor(rgba(78,88,100),ui.th.accent,hover);
            const auto ink = id<2 ? colors[id] : rgba(225,234,243);
            text(x,y-49,caption,12,ui.th.textDim,1);
            g.fillCircle(c,34*s,rim);
            g.fillCircle(c,(dragging?28:30)*s,rgba(42,50,61));
            for (int n=0;n<24;++n) {
                const float a = n*6.2831853f/24;
                Vec2 dir(std::sin(a),-std::cos(a));
                g.line(c+dir*((n%3 ? 26 : 23)*s),c+dir*(28*s),s,rgba(122,139,154));
            }
            const double steps = id==3 ? value/levelStep : std::round(3*std::log10(value));
            const double angle = steps*6.28318530718/24.;
            Vec2 dir((float)std::sin(angle),-(float)std::cos(angle));
            g.line(c+dir*(9*s),c+dir*(24*s),3*s,ink);
            text(x,y+49,formatSI(value,unit),14,dragging ? ui.th.accent : ui.th.text,1);
        };
        for (int k=0;k<2;++k) {
            float x = 638+184*k;
            auto show = k?"display2":"display1", coupling = k?"couple2":"couple1", pos = k?"pos2":"pos1";
            bool visible = props[show]!="Off";
            if (key(x-82,52,78,k?"CH2":"CH1",visible,true,
                    zh ? "显示或隐藏该通道，不影响触发源" : "Show or hide this trace without changing the trigger source")) setPartProp(pid,show,visible?"Off":"On");
            if (key(x+4,52,78,props[coupling],false,true,
                    zh ? "切换直流耦合、交流耦合和接地参考" : "Cycle DC, AC and ground reference"))
                setPartProp(pid,coupling,props[coupling]=="DC"?"AC":props[coupling]=="AC"?"GND":"DC");
            double v = bench::voltsDiv(props,k);
            knob(k,x,155,"VOLTS / DIV",v,"V",k?"scale2":"scale1",.002,5);
            double shift = bench::position(props,k);
            if (key(x-82,224,44,"↓")) setPartProp(pid,pos,num(std::max(-4.,shift-.25),2));
            if (key(x-30,224,60,"0 V")) setPartProp(pid,pos,"0");
            if (key(x+38,224,44,"↑")) setPartProp(pid,pos,num(std::min(4.,shift+.25),2));
        }
        knob(2,638,334,"SEC / DIV",span/10,"s","timeDiv",5e-9,50);
        knob(3,822,334,"TRIGGER LEVEL",level,"V","level",-300,300);
        if (key(556,412,120,"Source "+props["trigger"],false,true,
                zh ? "依次选择 CH1、CH2 和自由运行" : "Cycle CH1, CH2 and free running")) {
            if (props["trigger"]=="CH2") setPartProps(pid,{{"trigger","Free"},{"triggerMode","Auto"}});
            else setPartProp(pid,"trigger",free?"CH1":"CH2");
        }
        if (key(684,412,112,normal ? "Normal" : "Auto",normal,true,
                zh ? "自动模式无触发时持续刷新，正常模式等待有效触发并保持上一屏" :
                     "Auto runs without an edge. Normal holds the last full sweep until a valid trigger.")) {
            state.autorange = false;
            setPartProps(pid,{{"triggerMode",normal ? "Auto" : "Normal"},{"trigger",free ? "CH1" : props["trigger"]}});
        }
        if (key(804,412,100,pulse ? (negative?"Negative":"Positive") : props["slope"],false,!free,
                zh ? "切换触发边沿或脉冲极性" : "Toggle edge or pulse polarity"))
            setPartProp(pid,"slope",props["slope"]=="Rising"?"Falling":"Rising");
        if (key(556,462,88,"50%",false,canSetMidpoint,
                zh ? "把触发电平设为触发源峰谷中点" : "Set the level midway between the source peaks")) setMidpoint();
        if (key(652,462,116,"Force Trig",false,!stopped && !scan,
                zh ? "忽略触发条件，立即强制触发一次" : "Force one trigger without waiting for an edge")) simulator.forceTrigger(pid);
        if (key(776,462,128,"Default Setup",false,true,
                zh ? "恢复默认设置并开始采集" : "Restore defaults and begin acquisition")) {
            auto defaults = mergedProps("tbs1052b",{});
            defaults["timeDiv"] = "500us";
            defaults["acquire"] = "Sample";
            defaults["display2"] = "Off";
            setPartProps(pid,defaults);
            if (!simOn) toggleSim();
            state = Controls();
            simulator.acquire(pid,Mode::Run);
        }
    });
}
