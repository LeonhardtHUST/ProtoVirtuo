#include "app.h"
#include "i18n.h"
#include <cstdio>

// SIGLENT SDG1032X. The front panel previews one period of the programmed
// waveform. Only the simulation and the scope include the external load.
#include "bench.h"
#include <memory>

void App::openGenerator(int pid) {
    const auto* generator = doc.part(pid);
    if (!generator || generator->type != "sdg1032x" || readOnly) return;
    struct Panel {
        int channel = 0, parameter = 0, decade = 0;
        bool turning = false, period = false, levels = false;
        float startY = 0;
        double startValue = 0;
    };
    // UI::drawSheet copies its callback for each frame.
    auto panel = std::make_shared<Panel>();
    ui.openSheet("sdg1032x", "SIGLENT   SDG1032X    ·    "+generator->label, 852, 556, [this, pid, panel](Rect body) {
        const auto* part = doc.part(pid);
        if (!part || part->type != "sdg1032x" || readOnly) { ui.closeSheet(); return; }
        const bool zh = i18n::lang() == "zh-CN";
        const float s = std::min({ui.s, body.w / 816, body.h / 484});
        if (s <= 0) return;
        body.x += (body.w-816*s)/2;
        body.y += (body.h-484*s)/2;
        auto box = [&](float x, float y, float w, float h) { return Rect(body.x+x*s, body.y+y*s, w*s, h*s); };
        auto text = [&](float x, float y, const std::string& t, float px, uint32_t col, int align = 0) {
            g.text({body.x+x*s,body.y+y*s}, t, px*s, col, align);
        };
        auto& state = *panel;
        const uint32_t colors[] = {rgba(255,213,76), rgba(78,220,253)};
        const uint32_t muted = rgba(158,186,208);
        g.fillRoundRect(box(0,0,816,484), 10*s, ui.th.panel2);
        g.fillRoundRect(box(12,12,488,298), 8*s, rgba(17,32,46));
        Props props = part->effectiveProps();
        for (int k=0; k<2; ++k) {
            const auto suffix = std::to_string(k+1);
            const auto output = bench::Channel(props,k);
            const bool on = output.enabled;
            const auto wave = props["wave"+suffix] == "Off" ? "Sine" : props["wave"+suffix];
            const float x = 24 + 238*k;
            g.fillCircle(box(x,36,0,0).center(), 5*s, colors[k]);
            const auto name = wave == "Triangle" ? "Ramp" : wave;
            if (ui.button("gen.channel"+suffix,box(x+12,20,126,32),"CH"+suffix+"   "+name,BTN_NORMAL,state.channel == k)) {
                state.channel = k;
                state.parameter = 0;
                state.decade = 0;
            }
            const Rect button = box(x+144,20,78,32);
            if (ui.button("gen.output"+suffix,button,on ? "ON" : "OFF",BTN_NORMAL,on,!output.invalidArb)) {
                if (SDL_GetTicks() - in.pressTime >= 2000) {
                    setPartProp(pid,"load"+suffix,output.load == 0 ? "50" : "HiZ");
                } else {
                    setPartProps(pid, {{"wave"+suffix,wave},{"enable"+suffix,on ? "Off" : "On"}});
                }
            }
            ui.tooltip(button,zh ? "长按 2 秒切换高阻和 50 Ω 标定" : "Hold 2 s for HiZ / 50 Ω");
        }
        const int channel = state.channel;
        const uint32_t ink = colors[channel];
        const std::string n = std::to_string(channel+1);
        const bool inactive = props["wave"+n] == "Off" || props["enable"+n] == "Off";
        // Keep the selected shape visible and editable while the physical output is off.
        if (props["wave"+n] == "Off") props["wave"+n] = "Sine";
        props["enable"+n] = "On";
        const bench::Channel signal(props,channel);
        const bool arb = signal.wave == "Arb";
        const bool ramp = signal.wave == "Triangle";
        const double factor = signal.loadFactor();
        const char* waves[] = {"Sine","Square","Triangle","Arb"};
        for (int i=0; i<4; ++i) {
            if (ui.button("gen.wave"+std::to_string(i),box(514+74*i,12,70,38),i == 2 ? "Ramp" : waves[i],BTN_NORMAL,signal.wave == waves[i])) {
                setPartProps(pid, {{"wave"+n,waves[i]},{"enable"+n,inactive ? "Off" : "On"}});
                if (state.parameter == 4 && i != 1) state.parameter = 0;
            }
        }
        const char* keys[] = {"hz","vpp","offset","phase",ramp ? "symmetry" : "duty"};
        const char* labels[] = {state.period ? "Period" : "Frequency",state.levels ? "HighLevel" : "Amplitude",
                                state.levels ? "LowLevel" : "Offset","Phase",ramp ? "Symmetry" : "Duty"};
        const char* units[] = {state.period ? "s" : "Hz",state.levels ? "V" : "Vpp","V","°","%"};
        const int count = signal.wave == "Square" || ramp ? 5 : 4;
        if (state.parameter >= count) state.parameter = 0;
        const double values[] = {state.period ? 1/signal.hz : signal.hz,
            factor * (state.levels ? signal.offset + signal.peak : signal.peak*2),
            factor * (state.levels ? signal.offset - signal.peak : signal.offset),
            signal.phase*360, (ramp ? signal.symmetry : signal.duty)*100};
        auto number = [](double v) {
            char buf[48];
            std::snprintf(buf,sizeof buf,"%.12g",v);
            return std::string(buf);
        };
        for (int i=0; i<count; ++i) {
            const float y = 83 + 36*i;
            if (state.parameter == i) g.fillRoundRect(box(268,y-15,220,31),4*s,rgba(44,67,86));
            text(276,y,labels[i],13,muted);
            const auto v = values[i];
            const auto shown = i < 3 ? formatSI(v,units[i]) : number(v)+units[i];
            text(478,y,shown,15,ink,2);
            if (ui.button("gen.param"+std::to_string(i),box(12+98*i,320,94,36),labels[i],BTN_NORMAL,
                          state.parameter == i) || (in.pressed && ui.hovered(box(268,y-15,220,31)))) {
                if (i == 0 && state.parameter == 0) state.period = !state.period;
                if ((i == 1 || i == 2) && state.parameter == i) state.levels = !state.levels;
                state.parameter = i;
                state.decade = 0;
            }
        }
        for (int i=0;i<=8;++i) {
            g.line(box(30+i*28,76,0,0).center(), box(30+i*28,236,0,0).center(),s,rgba(47,71,91));
            g.line(box(30,76+i*20,0,0).center(), box(254,76+i*20,0,0).center(),s,i==4 ? muted : rgba(47,71,91));
        }
        if (signal.enabled) {
            const double scale = signal.peak + std::fabs(signal.offset);
            std::vector<Vec2> trace;
            for (int i=0;i<=256;++i)
                trace.push_back(box(30+i*224.f/256,156-73*signal.sample(i/(256*signal.hz))/scale,0,0).center());
            g.polyline(trace,2*s,ink);
        } else text(142,155,"INVALID ARB",15,ink,1);
        const std::string load = signal.load == 0 ? "HiZ" : formatSI(signal.load,"Ω");
        text(30,272,"PREVIEW    /    "+load+(signal.inverted ? "    /    INV" : ""),13,muted);
        text(390,276,formatSI(1/signal.hz,"s")+"   /   Rs 50 Ω",14,muted,2);

        const int i = state.parameter;
        const auto key = keys[i]+n;
        const bool period = i == 0 && state.period;
        const double v = values[i];
        auto apply = [&](double next) {
            if (!std::isfinite(next) || (period && next <= 0)) return;
            // Store open-circuit volts. Changing just the display load must
            // leave the physical waveform (including its offset) unchanged.
            if (i == 1 || i == 2) {
                const double limit = signal.voltageLimit();
                next /= factor;
                if (state.levels) {
                    double high = signal.offset + signal.peak, low = signal.offset - signal.peak;
                    if (i == 1) high = std::clamp(next,std::min(limit,low+.002),limit);
                    else low = std::clamp(next,-limit,std::max(-limit,high-.002));
                    setPartProps(pid,{{"vpp"+n,number(high-low)},{"offset"+n,number((high+low)/2)}});
                    return;
                }
            }
            auto trial = props;
            trial[key] = number(period ? 1/next : next);
            const bench::Channel adjusted(trial,channel);
            const double stored[] = {adjusted.hz,adjusted.peak*2,adjusted.offset,adjusted.phase*360,
                                     (ramp ? adjusted.symmetry : adjusted.duty)*100};
            setPartProp(pid,key,number(stored[i]));
        };
        text(518,80,labels[i],14,ui.th.text);
        auto field = number(v);
        if (ui.textField("gen.value"+key+labels[i],box(600,62,156,36),field))
            apply(parseSI(field,v));
        text(764,80,units[i],14,ui.th.textDim);

        // Drag on the dial to preview a change. Release makes a single undo entry.
        const auto dial = box(598,119,126,126);
        const Vec2 center = dial.center();
        const double step = std::pow(10.,state.decade + (period ? -6 : i == 1 || i == 2 ? -1 : 0));
        if (ui.hovered(dial) && in.pressed) {
            state.turning = true;
            state.startValue = v;
            state.startY = in.mouse.y;
        }
        double preview = v;
        if (state.turning) {
            preview = state.startValue + std::round((state.startY-in.mouse.y)/(5*s))*step;
            if (in.released || !in.down) { state.turning = false; apply(preview); }
        } else if (ui.hovered(dial) && in.wheelY != 0) apply(v + (in.wheelY > 0 ? step : -step));
        g.fillCircle(center,62*s,rgba(77,87,96));
        g.fillCircle(center,56*s,rgba(201,208,215));
        g.fillCircle(center,45*s,rgba(236,239,242));
        const double angle = preview/step*.18-1.57;
        g.fillCircle(center + Vec2(std::cos(angle),std::sin(angle))*(34*s),9*s,rgba(91,105,117));
        if (ui.button("gen.minus",box(516,159,60,43),"−")) apply(v-step);
        if (ui.button("gen.plus",box(744,159,60,43),"+")) apply(v+step);
        if (ui.button("gen.fine",box(516,266,64,34),"÷10")) state.decade = std::max(-6,state.decade-1);
        if (ui.button("gen.coarse",box(740,266,64,34),"×10")) state.decade = std::min(6,state.decade+1);
        text(660,283,state.turning ? number(preview) : "Step  "+number(step),14,ui.th.text,1);
        if (ui.button("gen.hiz",box(516,320,62,36),"HiZ",BTN_NORMAL,signal.load == 0))
            setPartProp(pid,"load"+n,"HiZ");
        if (ui.button("gen.load",box(582,320,72,36),"50 Ω",BTN_NORMAL,signal.load == 50))
            setPartProp(pid,"load"+n,"50");
        std::string ohms = signal.load == 0 ? "" : number(signal.load);
        if (ui.textField("gen.ohms"+n,box(658,320,126,36),ohms,"50 – 100k")) {
            const double r = parseSI(ohms,0);
            if (r > 0 && std::isfinite(r)) setPartProp(pid,"load"+n,number(std::clamp(r,50.,100000.)));
        }
        text(790,338,"Ω",14,ui.th.textDim);
        if (ui.button("gen.invert",box(406,259,76,34),"Invert",BTN_NORMAL,signal.inverted))
            setPartProp(pid,"polarity"+n,signal.inverted ? "Normal" : "Invert");
        if (arb) {
            text(14,379,zh ? "任意波   /   2 到 16384 个采样点，逗号分隔，范围 −1 到 +1" :
                 "Arb   /   2 – 16384 samples, comma-separated, −1 … +1",13,ui.th.text);
            auto points = props["arb"+n];
            if (ui.textField("gen.arb"+n,box(12,394,484,36),points)) setPartProp(pid,"arb"+n,points);
        } else {
            text(14,394,"CH"+n+"    /    "+(ramp ? "Ramp" : signal.wave)+"    /    "+(inactive ? "OFF" : "ON"),17,ui.th.text);
        }
        if (ui.button("gen.sim",box(516,383,288,48),tr(simOn ? "tb.stop" : "tb.simulate"),BTN_PRIMARY)) toggleSim();
        text(14,458,zh ? "再按频率键切换周期，再按幅值或偏置键切换高低电平。长按输出键 2 秒切换高阻和 50 Ω 标定。" :
             "Press Frequency again for period, Amplitude or Offset for levels. Hold Output 2 s for HiZ / 50 Ω.",13,ui.th.textDim);
    });
}
