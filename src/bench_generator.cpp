#include "app.h"
#include "i18n.h"
#include <cstdio>

// SIGLENT SDG1032X. The front panel previews one period of the programmed
// waveform or the sweep frequency profile. Only the simulation and the scope include the external load.
#include "bench.h"
#include <memory>

namespace {
void enterDigit(std::string& entry, char key) {
    if (key=='-') {
        if (!entry.empty() && entry.front()=='-') entry.erase(0,1);
        else entry.insert(0,1,'-');
        return;
    }
    if (entry.size()>=14) return;
    if (key=='.') {
        if (entry.find('.')!=std::string::npos) return;
        if (entry.empty() || entry=="-") entry += '0';
    }
    entry += key;
}
}

void App::openGenerator(int pid) {
    const auto* generator = doc.part(pid);
    if (!generator || generator->type != "sdg1032x" || readOnly) return;
    struct Panel {
        int channel = 0, parameter = 0, decade = 0;
        bool centerSpan = false, turning = false, period = false, levels = false, keypad = false;
        std::string entry;
        float startY = 0;
        double startValue = 0;
    };
    // Keep edits local to this instrument across frames and window moves.
    auto panel = std::make_shared<Panel>();
    ui.openInstrumentWindow(pid, "sdg1032x", "SIGLENT SDG1032X / "+generator->label, 852, 556, [this, pid, panel](Rect body) {
        const auto* part = doc.part(pid);
        if (!part || part->type != "sdg1032x" || readOnly) { ui.closeInstrumentWindow(); return; }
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
        // Keep partially typed numbers local. A unit softkey or Enter commits
        // once, even when a high/low edit changes two stored properties.
        const bool keyInput = !ui.editingText() && !ui.hasDialog() && !in.cmd() && !state.turning && !in.down;
        if (keyInput) {
            for (auto code : in.keys) {
                char ch = 0;
                if (code >= SDLK_0 && code <= SDLK_9) ch = '0' + (code-SDLK_0);
                else if (code >= SDLK_KP_1 && code <= SDLK_KP_9) ch = '1' + (code-SDLK_KP_1);
                else if (code == SDLK_KP_0) ch = '0';
                else if (code == SDLK_PERIOD || code == SDLK_KP_PERIOD) ch = '.';
                else if (code == SDLK_MINUS || code == SDLK_KP_MINUS) ch = '-';
                if (ch) state.keypad = true;
                if (state.keypad && (code==SDLK_LEFT || code==SDLK_BACKSPACE) && !state.entry.empty())
                    state.entry.pop_back();
                if (state.keypad && code==SDLK_DELETE) state.entry.clear();
                if (ch) enterDigit(state.entry,ch);
            }
        }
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
            const float x = 28 + 236*k;
            g.fillCircle(box(x,37,0,0).center(), 5*s, colors[k]);
            const auto name = output.sweeping ? "Sweep" : wave == "Triangle" ? "Ramp" : wave;
            if (ui.button("gen.channel"+suffix,box(x+12,20,124,34),"CH"+suffix+"  "+name,BTN_NORMAL,state.channel == k,!state.keypad)) {
                state.channel = k;
                state.parameter = 0;
                state.decade = 0;
            }
            const Rect button = box(x+144,20,76,34);
            if (ui.button("gen.output"+suffix,button,on ? "ON" : "OFF",BTN_NORMAL,on,!output.invalidArb)) {
                if (SDL_GetTicks() - in.pressTime >= 2000) {
                    setPartProp(pid,"load"+suffix,output.load == 0 ? "50" : "HiZ");
                } else {
                    setPartProps(pid, {{"wave"+suffix,wave},{"enable"+suffix,on ? "Off" : "On"}});
                }
            }
            if (in.down && button.contains(in.pressPos) && ui.hovered(button) && !output.invalidArb) {
                float fraction = std::min(1.f,(SDL_GetTicks()-in.pressTime)/2000.f);
                g.fillRect({button.x,button.b()+2*s,button.w*fraction,2*s},colors[k]);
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
            if (ui.button("gen.wave"+std::to_string(i),box(516+74*i,12,66,38),i == 2 ? "Ramp" : waves[i],BTN_NORMAL,signal.wave == waves[i],!state.keypad)) {
                setPartProps(pid, {{"wave"+n,waves[i]},{"enable"+n,inactive ? "Off" : "On"}});
                if (state.parameter == 4 && i != 1) state.parameter = 0;
            }
        }
        const bool sweep = signal.sweeping;
        const bool rateMode = !sweep && signal.trueArb && !signal.invalidArb;
        const bool showRate = rateMode && !state.period;
        const bool showPeriod = !sweep && !rateMode && state.period;
        const char* keys[] = {"hz","vpp","offset","phase",ramp ? "symmetry" : "duty"};
        const char* labels[] = {showRate ? "SRate" : showPeriod ? "Period" : "Frequency",state.levels ? "HighLevel" : "Amplitude",
                                state.levels ? "LowLevel" : "Offset","Phase",ramp ? "Symmetry" : "Duty"};
        const char* units[] = {showRate ? "Sa/s" : showPeriod ? "s" : "Hz",state.levels ? "V" : "Vpp","V","°","%"};
        if (sweep) {
            keys[0] = "sweepStart"; keys[1] = "sweepStop"; keys[2] = "sweepTime";
            labels[0] = state.centerSpan ? "Mid Freq" : "Start Freq";
            labels[1] = state.centerSpan ? "Freq Span" : "Stop Freq";
            labels[2] = "Time";
            units[0] = units[1] = "Hz"; units[2] = "s";
        }
        const int count = sweep ? 3 : signal.wave == "Square" || ramp ? 5 : 4;
        if (state.parameter >= count) state.parameter = 0;
        double values[] = {showRate ? signal.hz*signal.points.size() : showPeriod ? 1/signal.hz : signal.hz,
            factor * (state.levels ? signal.offset + signal.peak : signal.peak*2),
            factor * (state.levels ? signal.offset - signal.peak : signal.offset),
            signal.phase*360, (ramp ? signal.symmetry : signal.duty)*100};
        const double mid = (signal.sweepStop + signal.sweepStart)/2;
        const double span = signal.sweepStop - signal.sweepStart;
        if (sweep) {
            values[0] = state.centerSpan ? mid : signal.sweepStart;
            values[1] = state.centerSpan ? span : signal.sweepStop;
            values[2] = signal.sweepTime;
        }
        auto number = [](double v) {
            char buf[48];
            std::snprintf(buf,sizeof buf,"%.12g",v);
            return std::string(buf);
        };
        for (int i=0; i<count; ++i) {
            const float y = 83 + 36*i;
            if (state.parameter == i) g.fillRoundRect(box(268,y-15,220,31),4*s,rgba(44,67,86));
            text(278,y,labels[i],14,muted);
            const auto v = values[i];
            const auto shown = i < 3 ? formatSI(v,units[i]) : number(v)+units[i];
            g.text(box(478,y,0,0).center(),shown,15*s,ink,2,FONT_MONO);
            const float width = (488.f-6*(count-1))/count;
            if (ui.button("gen.param"+std::to_string(i),box(12+(width+6)*i,320,width,36),labels[i],BTN_NORMAL,
                          state.parameter == i,!state.keypad) || (!state.keypad && in.pressed && ui.hovered(box(268,y-15,220,31)))) {
                if (state.parameter == i) {
                    if (sweep && i < 2) state.centerSpan = !state.centerSpan;
                    else if (!sweep && i == 0) state.period = !state.period;
                    else if (!sweep && (i == 1 || i == 2)) state.levels = !state.levels;
                }
                state.parameter = i;
                state.decade = 0;
            }
        }
        for (int i=0;i<=8;++i) {
            g.line(box(30+i*28,76,0,0).center(), box(30+i*28,236,0,0).center(),s,rgba(47,71,91));
            g.line(box(30,76+i*20,0,0).center(), box(254,76+i*20,0,0).center(),s,i==4 ? muted : rgba(47,71,91));
        }
        if (!signal.enabled) text(142,155,"INVALID ARB",15,ink,1);
        else if (sweep) {
            // Only the profile is drawn here. Sampling a full RF sweep at LCD
            // resolution would produce a misleading aliased carrier preview.
            std::vector<Vec2> trace;
            for (int j=0; j<=128; ++j) {
                double u = j/128.;
                if (signal.upDown) u = 1-std::abs(2*u-1);
                else if (signal.down) u = 1-u;
                const double height = span == 0 ? .5 : signal.sweepLog ?
                    std::expm1(signal.sweepLog*u)/std::expm1(signal.sweepLog) : u;
                trace.push_back(box(30+224*j/128.f,228-144*height,0,0).center());
            }
            g.polyline(trace,2*s,ink);
            text(278,199,"Amplitude",14,muted);
            text(478,199,formatSI(signal.peak*2*factor,"Vpp"),15,ink,2);
            text(278,225,"Offset",14,muted);
            text(478,225,formatSI(signal.offset*factor,"V"),15,ink,2);
        } else {
            const double scale = signal.peak + std::fabs(signal.offset);
            std::vector<Vec2> trace;
            for (int i=0;i<=256;++i) {
                Vec2 pt = box(30+i*224.f/256,156-73*signal.sample(i/(256*signal.hz))/scale,0,0).center();
                if (rateMode && i && trace.back().y != pt.y) trace.push_back({pt.x,trace.back().y});
                trace.push_back(pt);
            }
            g.polyline(trace,2*s,ink);
        }
        const std::string load = signal.load == 0 ? "HiZ" : formatSI(signal.load,"Ω");
        text(30,276,sweep ? "f(t)" : "PREVIEW",13,muted);
        g.fillRect(box(106,267,1,18),rgba(62,87,107));
        text(120,276,load,14,ink);
        text(238,276,formatSI(sweep ? signal.sweepTime*(signal.upDown ? 2 : 1) : 1/signal.hz,"s"),14,muted,2);
        g.fillRect(box(252,267,1,18),rgba(62,87,107));
        text(268,276,"Rs 50 Ω",14,muted);
        if (signal.inverted) text(390,276,"INV",14,ink,2);

        const int i = state.parameter;
        const auto key = keys[i]+n;
        const bool period = i == 0 && showPeriod;
        const bool rate = i == 0 && showRate;
        const double v = values[i];
        const bool duration = sweep && i == 2;
        auto apply = [&](double next) {
            if (!std::isfinite(next) || (period && next <= 0)) return;
            if (sweep) {
                if (duration) setPartProp(pid,key,number(std::clamp(next,.001,500.)));
                else {
                    const double limit = signal.maximumHz, lower = signal.minimumHz;
                    double start = signal.sweepStart, stop = signal.sweepStop;
                    if (state.centerSpan) {
                        double half = span/2, center = mid;
                        if (i == 0) center = std::clamp(next,lower+half,std::max(lower+half,limit-half));
                        else half = std::clamp(next/2,0.,std::max(0.,std::min(center-lower,limit-center)));
                        start = center-half;
                        stop = center+half;
                    } else if (i == 0) start = std::clamp(next,lower,std::max(lower,stop));
                    else stop = std::clamp(next,start,limit);
                    setPartProps(pid,{{"sweepStart"+n,number(start)},{"sweepStop"+n,number(stop)}});
                }
                return;
            }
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
            trial[key] = number(period ? 1/next : rate ? next/signal.points.size() : next);
            const bench::Channel adjusted(trial,channel);
            const double stored[] = {adjusted.hz,adjusted.peak*2,adjusted.offset,adjusted.phase*360,
                                     (ramp ? adjusted.symmetry : adjusted.duty)*100};
            setPartProp(pid,key,number(stored[i]));
        };
        text(516,80,labels[i],14,ui.th.text);
        text(764,80,units[i],14,ui.th.textDim);
        if (state.keypad) {
            // SDG1000X manual §1.6 and §2.1: left arrow deletes one
            // digit, unit keys complete the number in the selected unit.
            g.fillRoundRect(box(600,62,156,36),6*s,rgba(17,32,46));
            g.text(box(746,80,0,0).center(),state.entry.empty() ? "_" : state.entry,14*s,ink,2,FONT_MONO);
            const char* captions[] = {"7","8","9","4","5","6","1","2","3","±","0","."};
            for (int j=0;j<12;++j) {
                if (ui.button("gen.pad"+std::to_string(j),box(516+74*(j%3),114+48*(j/3),66,42),captions[j]))
                    enterDigit(state.entry,j==9 ? '-' : captions[j][0]);
            }
            const bool positive = sweep ? !(state.centerSpan && i==1) : i==0 || (i==1 && !state.levels);
            const double entered = std::strtod(state.entry.c_str(),nullptr);
            const bool valid = !state.entry.empty() && state.entry!="-" && (positive ? entered>0 : !sweep || entered>=0);
            double multiplier = 0;
            auto unit = [&](int row, const std::string& label, double scale) {
                if (ui.button("gen.scale"+std::to_string(row),box(738,114+48*row,66,42),label,
                              BTN_NORMAL,false,valid)) multiplier = scale;
            };
            if (period || duration) {
                unit(0,"s",1); unit(1,"ms",1e-3); unit(2,"µs",1e-6); unit(3,"ns",1e-9);
            } else if (rate) {
                unit(0,"MSa/s",1e6); unit(1,"kSa/s",1e3); unit(2,"Sa/s",1); unit(3,"mSa/s",1e-3);
            } else if (sweep || i==0) {
                unit(0,"MHz",1e6); unit(1,"kHz",1e3); unit(2,"Hz",1); unit(3,"mHz",1e-3);
            } else {
                unit(0,units[i],1);
                if (i==1 || i==2) unit(1,std::string("m")+units[i],1e-3);
            }
            if (ui.button("gen.erase",box(516,320,66,36),"←",BTN_NORMAL,false,!state.entry.empty()))
                state.entry.pop_back();
            if (ui.button("gen.clear",box(590,320,66,36),zh ? "清空" : "Clear")) state.entry.clear();
            bool cancel = ui.button("gen.cancel",box(664,320,66,36),zh ? "取消" : "Cancel");
            if (keyInput && in.key(SDLK_ESCAPE)) { ui.keepSheetOpen(); cancel=true; }
            if (ui.button("gen.enter",box(738,320,66,36),zh ? "确认" : "Enter",BTN_PRIMARY,false,valid)
                || (keyInput && valid && (in.key(SDLK_RETURN) || in.key(SDLK_KP_ENTER)))) multiplier=1;
            if (cancel || multiplier) {
                if (!cancel) apply(entered*multiplier);
                state.entry.clear();
                state.keypad=false;
            }
        } else {
            auto field = number(v);
            if (ui.textField("gen.value"+key+labels[i],box(600,62,156,36),field))
                apply(parseSI(field,v));

            // Drag on the dial to preview a change. Release makes a single undo entry.
            const auto dial = box(598,119,126,126);
            const Vec2 center = dial.center();
            const double step = std::pow(10.,state.decade + (sweep ? (duration ? -3 : 0) : period ? -6 : i == 1 || i == 2 ? -1 : 0));
            const bool overDial = ui.hovered(dial) && dist(in.mouse,center)<=63*s;
            if (overDial && in.pressed) {
                state.turning = true;
                state.startValue = v;
                state.startY = in.mouse.y;
            }
            double preview = v;
            if (state.turning) {
                preview = state.startValue + std::round((state.startY-in.mouse.y)/(5*s))*step;
                if (in.released || !in.down) {
                    state.turning = false;
                    if (preview!=state.startValue) apply(preview);
                }
            } else if (overDial) {
                const int ticks = ui.wheelSteps("gen."+std::to_string(pid)+"."+key+labels[i],dial);
                if (ticks) apply(v+ticks*step);
            }
            if (overDial) ui.tooltip(dial,zh ? "上下拖动或滚动调节，左右方向键切换步进" :
                "Drag vertically or scroll to adjust. Left / right changes the step.");
            const auto hover = ui.transition("gen.dial",overDial || state.turning);
            g.fillCircle(center,62*s,mixColor(rgba(77,87,96),ui.th.accent,hover));
            g.fillCircle(center,56*s,rgba(201,208,215));
            g.fillCircle(center,45*s,rgba(236,239,242));
            for (int mark=0;mark<24;++mark) {
                const auto a = mark*.26179939f;
                Vec2 dir{std::cos(a),std::sin(a)};
                g.line(center+dir*(48*s),center+dir*(54*s),s,rgba(110,123,135));
            }
            const double angle = preview/step*.18-1.57;
            g.fillCircle(center + Vec2(std::cos(angle),std::sin(angle))*(34*s),9*s,rgba(91,105,117));
            if (ui.button("gen.minus",box(516,159,60,43),"−")) apply(v-step);
            if (ui.button("gen.plus",box(744,159,60,43),"+")) apply(v+step);
            if (keyInput && in.key(SDLK_RIGHT)) state.decade = std::max(-6,state.decade-1);
            if (keyInput && in.key(SDLK_LEFT)) state.decade = std::min(6,state.decade+1);
            if (ui.button("gen.fine",box(516,266,64,34),"÷10")) state.decade = std::max(-6,state.decade-1);
            if (ui.button("gen.coarse",box(740,266,64,34),"×10")) state.decade = std::min(6,state.decade+1);
            const auto shownStep = i<3 ? formatSI(step,units[i]) : number(step)+units[i];
            const auto shownValue = i<3 ? formatSI(preview,units[i]) : number(preview)+units[i];
            const auto readout = state.turning ? shownValue : (zh ? "步进 " : "Step ")+shownStep;
            text(660,283,g.ellipsize(readout,14*s,150*s),14,ui.th.text,1);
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
        }
        if (ui.button("gen.invert",box(406,259,76,34),"Invert",BTN_NORMAL,signal.inverted,!state.keypad))
            setPartProp(pid,"polarity"+n,signal.inverted ? "Normal" : "Invert");
        if (state.keypad) {
            text(14,392,zh ? "选择单位键直接应用，或按确认使用显示的单位。" :
                 "Choose a unit to apply, or press Enter for the displayed unit.",14,ui.th.text);
            text(14,416,zh ? "按左箭头退格，按 Esc 取消编辑。" :
                 "Left arrow deletes a digit. Esc cancels the edit.",13,ui.th.textDim);
        } else if (arb) {
            text(14,377,zh ? "2–16384 点，逗号分隔，范围 −1 到 +1" :
                 "2–16384 points, comma-separated, −1 … +1",13,ui.th.text);
            if (ui.button("gen.dds",box(336,362,64,28),"DDS",BTN_NORMAL,!signal.trueArb))
                setPartProp(pid,"arbMode"+n,"DDS");
            if (ui.button("gen.truearb",box(406,362,94,28),"TrueArb",BTN_NORMAL,signal.trueArb)) {
                state.parameter = state.decade = 0;
                state.period = false;
                setPartProp(pid,"arbMode"+n,"TrueArb");
            }
            auto points = props["arb"+n];
            if (ui.textField("gen.arb"+n,box(12,394,488,36),points)) setPartProp(pid,"arb"+n,points);
        } else {
            text(14,406,"CH"+n+" / "+(ramp ? "Ramp" : signal.wave),17,ui.th.text);
            text(490,406,inactive ? "OFF" : "ON",15,inactive ? ui.th.textDim : ui.th.accent,2);
        }
        if (ui.button("gen.keypad",box(516,382,106,48),zh ? "数字键盘" : "Keypad",BTN_NORMAL,state.keypad,!state.keypad))
            state.keypad=true;
        if (ui.button("gen.sim",box(630,382,174,48),tr(simOn ? "tb.stop" : "tb.simulate"),BTN_PRIMARY)) toggleSim();
        if (ui.button("gen.sweep",box(708,440,96,36),"Sweep",BTN_NORMAL,sweep,!state.keypad)) {
            state.parameter = state.decade = 0;
            setPartProp(pid,"sweep"+n,sweep ? "Off" : "Linear");
        }
        if (sweep) {
            if (ui.button("gen.type",box(516,440,90,36),signal.logarithmic ? "Log" : "Linear",BTN_NORMAL,false,!state.keypad)) {
                Props update{{"sweep"+n,signal.logarithmic ? "Linear" : "Log"}};
                if (signal.upDown) update["sweepDir"+n] = "Up";
                setPartProps(pid,update);
            }
            if (ui.button("gen.dir",box(612,440,90,36),signal.upDown ? "Up/Down" : signal.down ? "Down" : "Up",BTN_NORMAL,false,!state.keypad))
                setPartProp(pid,"sweepDir"+n,signal.down ? (signal.logarithmic ? "Up" : "UpDown") : signal.upDown ? "Up" : "Down");
            text(14,458,zh ? "内部触发 / 再按起止频率键，切换中心频率与跨度。" :
                 "Internal / Press a frequency key again for Mid Freq and Span.",13,ui.th.textDim);
        } else if (rateMode)
            text(14,458,(zh ? "采样率 / 频率   " : "SRate / Frequency   ")+formatSI(signal.hz*signal.points.size(),"Sa/s")+
                 " = "+formatSI(signal.hz,"Hz")+" × "+std::to_string(signal.points.size()),13,ui.th.textDim);
        else text(14,458,zh ? "再按频率键切换周期，再按幅值或偏置键切换高低电平。长按输出键 2 秒切换高阻和 50 Ω 标定。" :
             "Repeat Frequency for period or Amplitude for levels. Hold Output 2 s for HiZ / 50 Ω.",13,ui.th.textDim);
    });
}
