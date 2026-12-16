#include "app.h"
#include "i18n.h"
#include <cstdio>

// UNI-T UTP1306. See docs/UTP1306.md for front-panel and protection behavior.
#include "bench.h"
#include <memory>

void App::openSupply(int pid) {
    const auto* part = doc.part(pid);
    if (!part || part->type != "utp1306" || readOnly) return;
    struct Panel {
        int digit[2] = {2, 2};
        int protection = -1;
        int preset = -1;
        Uint64 memoryUntil = 0;
        bool stored = false;
        int focus = -1;
        Uint64 lastEdit = 0;
        int dial = -1;
        bool rotary = false;
        double lastAngle = 0, travel = 0;
        bool dragged = false;
        bool longPress = false;
    };
    auto state = std::make_shared<Panel>();
    ui.openInstrumentWindow(pid, "utp1306", "UNI-T UTP1306 / " + part->label, 800, 520, [this, pid, state](Rect body) {
        const auto* p = doc.part(pid);
        if (!p || p->type != "utp1306" || readOnly) { ui.closeInstrumentWindow(); return; }
        const auto props = p->effectiveProps();
        const bool zh = i18n::lang() == "zh-CN";
        const bool powered = p->prop("mains") != "Off";
        const bool on = powered && p->prop("output") == "On";
        const bool locked = p->prop("panelLock") == "On";
        const auto now = SDL_GetTicks();
        const bool held = now - in.pressTime >= 650;
        const float s = std::min({ui.s,body.w / 764.f,body.h / 448.f});
        if (s<=0) return;
        const float left = body.center().x - 382*s, top = body.center().y - 224*s;
        auto R = [&](float x, float y, float w, float h) { return Rect(left+x*s, top+y*s, w*s, h*s); };
        auto label = [&](float x, float y, const std::string& t, float px, uint32_t col, int align = 0) {
            g.text({left+x*s, top+y*s}, t, px*s, col, align);
        };
        auto number = [](int ch, double value) {
            char b[48];
            std::snprintf(b, sizeof b, ch ? "%05.3f" : "%05.2f", value);
            return std::string(b);
        };
        auto& panel = *state;
        if (in.pressed) {
            panel.dial = -1;
            panel.dragged = panel.longPress = false;
        }
        // Trigger a hold while the indicator is still visible under the
        // pointer. Releasing it must not generate a second, short press.
        auto hold = [&](Rect hit, bool clicked) {
            if (!held || panel.longPress || panel.dragged) return false;
            if (!clicked && !(in.down && hit.contains(in.pressPos) && ui.hovered(hit))) return false;
            panel.longPress = true;
            return true;
        };
        // Long-press feedback uses the same threshold as the action.
        auto holdMeter = [&](Rect hit) {
            if (!in.down || panel.dragged || !hit.contains(in.pressPos) || !ui.hovered(hit)) return;
            const float fraction = std::min(1.f,(now-in.pressTime)/650.f);
            g.fillRoundRect({hit.x+6*s,hit.b()-5*s,(hit.w-12*s)*fraction,3*s},s,ui.th.accent);
        };
        if (locked) panel.protection = panel.focus = panel.dial = -1;
        if (panel.focus != panel.protection && now - panel.lastEdit >= 2000) panel.focus = -1;
        const auto it = sim.meterText.find(pid);
        const std::string meter = simOn && it != sim.meterText.end() ? it->second : "";
        const bool trip = on && meter.rfind("-ER",0) == 0;
        double value[2] = {bench::volts(props), bench::amps(props)};
        const double threshold[2] = {bench::setting(props,"ovp",32,0,32), bench::setting(props,"ocp",6,0,6)};
        const bool enabled[2] = {p->prop("ovpEnable") == "On", p->prop("ocpEnable") == "On"};
        const auto ink = ui.th.text, dim = ui.th.textDim;
        const auto red = rgba(255,95,86), green = rgba(106,239,166), muted = rgba(147,163,180);
        const Rect powerSwitch = R(0,0,145,38);
        if (ui.button("ps-mains",powerSwitch,powered ? "POWER   I" : "POWER   O",BTN_NORMAL,powered)) {
            // A cold start must not re-energize a previously connected load.
            setPartProps(pid,{{"mains",powered ? "Off" : "On"},{"output","Off"}});
            panel = Panel{};
            return;
        }
        ui.tooltip(powerSwitch,zh ? "后面板电源开关。开机时输出保持关闭" :
                                    "Rear power switch. The output is off on power-up.");
        g.fillRect(R(160,9,1,20),ui.th.border);
        label(178,19,"32 V / 6 A / 192 W",15,dim);
        const auto ripple = p->prop("ripple");
        const bool stress = ripple=="100Hz" || ripple=="120Hz";
        const Rect noise = R(345,0,132,38);
        if (ui.button("ps-ripple",noise,std::string(zh ? "纹波 " : "Ripple ") +
                      (stress ? ripple : zh ? "关" : "Off"), BTN_NORMAL,stress,powered && !locked))
            setPartProp(pid,"ripple",!stress ? "100Hz" : ripple=="100Hz" ? "120Hz" : "Off");
        ui.tooltip(noise,zh ? "仿真测试 / 10 mV 或 5 mA RMS 正弦纹波" :
                              "Simulation test / 10 mV or 5 mA RMS sinusoidal ripple");
        if (powered && panel.preset>=0 && now<panel.memoryUntil) {
            auto status = panel.stored ? (zh ? "已保存" : "Saved") : (zh ? "已调取" : "Recalled");
            label(580,19,"M"+std::to_string(panel.preset+1)+"  "+status,14,ui.th.accent,2);
        }
        if (ui.button("ps-run",R(602,0,162,38),tr(simOn ? "tb.stop" : "tb.simulate"), BTN_PRIMARY)) toggleSim();
        g.fillRoundRect(R(0,52,764,117),10*s,rgba(24,32,42));
        g.fillRect(R(260,70,1,81),rgba(53,67,84));
        g.fillRect(R(520,70,1,81),rgba(53,67,84));
        if (!powered) {
            panel = Panel{};
            label(642,111,"POWER OFF",16,muted,1);
            label(382,256,zh ? "整机已关机" : "Supply powered off",21,ink,1);
            label(382,297,zh ? "按 POWER 开机，确认设定后按 ON/OFF 接通输出。" :
                               "Press POWER, check the settings, then press ON/OFF to enable output.",14,dim,1);
            return;
        }
        const bool live = simOn && on && !trip;
        const bool cv = live && meter.rfind("CV ",0)==0;
        const bool cc = live && meter.rfind("CC ",0)==0;
        if (trip) label(642,92,meter,23,red,1);
        else if (live && meter.rfind("EXT ",0)==0) label(642,92,zh ? "外部电压" : "EXT VOLTAGE",17,red,1);
        else {
            g.fillCircle(R(552,84,14,14).center(),6*s,cv ? red : rgba(79,47,49));
            label(578,91,"CV",20,cv ? red : muted);
            g.fillCircle(R(660,84,14,14).center(),6*s,cc ? green : rgba(37,69,59));
            label(686,91,"CC",20,cc ? green : muted);
        }
        g.fillCircle(R(552,132,14,14).center(),5*s,locked ? green : rgba(37,69,59));
        label(578,139,"LOCK",13,locked ? green : muted);
        label(742,139,!simOn ? "SET" : !on || trip ? "OFF" : "OUTPUT",13,live ? green : muted,2);
        double actual[2] = {value[0],value[1]};
        if (trip) actual[0] = actual[1] = 0;
        const bool valid = !live || std::sscanf(meter.c_str(), "%*s %lfV %lfA", &actual[0], &actual[1]) == 2;
        // Each press selects one of four decimal places. The two encoders
        // remember their positions independently, even when setting a trip.
        for (int ch=0;ch<2;++ch) {
            const float x = ch ? 388 : 0;
            const bool protect = panel.protection == ch;
            const auto key = protect ? (ch ? "ocp" : "ovp") : (ch ? "limit" : "voltage");
            const char* unit = ch ? "A" : "V";
            const double original = protect ? threshold[ch] : value[ch];
            const double step = std::pow(10., (ch ? 0 : 1) - panel.digit[ch]);
            const float y = 184;
            const std::string id = ch ? "ps-i" : "ps-v";
            Rect knob = R(x+262,y+13,96,96);
            const bool overKnob = ui.hovered(knob) && dist(in.mouse,knob.center())<=48*s;
            const Vec2 center = knob.center();
            const auto angleAt = [&](Vec2 pt) { return std::atan2(pt.y-center.y,pt.x-center.x); };
            if (!locked && in.pressed && overKnob) {
                panel.dial = ch;
                panel.rotary = dist(in.pressPos,center) >= 31*s;
                panel.lastAngle = angleAt(in.pressPos);
                panel.travel = 0;
            }
            if (overKnob) {
                if (locked) ui.tooltip(knob,zh ? "长按电流旋钮解锁" : "Hold CURRENT to unlock");
                else ui.tooltip(knob,zh ? "短按选位。沿外圈旋转、上下拖动中心或滚动调节" :
                                         "Press to select a digit. Turn the rim, drag the center vertically or scroll.");
            }
            int ticks = 0;
            if (panel.dial == ch && !panel.longPress && (in.down || in.released)) {
                if (panel.rotary) {
                    // SDL coordinates increase downwards, so increasing angles
                    // turn clockwise. Unwrap the seam over multiple revolutions.
                    const auto angle = angleAt(in.mouse);
                    if (dist(in.mouse,center) >= 12*s)
                        panel.travel += std::remainder(angle-panel.lastAngle, 6.283185307179586);
                    panel.lastAngle = angle;
                    ticks = (int)std::round(panel.travel * (24 / 6.283185307179586));
                } else ticks = (int)((in.pressPos.y-in.mouse.y)/(6*s));
                if (ticks) panel.dragged = true;
                if (panel.dragged) { panel.focus = ch; panel.lastEdit = now; }
            }
            if (!locked && overKnob && panel.dial != ch)
                ticks = ui.wheelSteps("ps."+std::to_string(pid)+"."+key,knob);
            double setting = std::clamp(original + ticks*step,0.,ch ? 6. : 32.);
            g.fillRoundRect(R(x,y,376,123),10*s,ui.th.panel2);
            label(x+15,y+20,protect ? (ch ? "OCP" : "OVP") : (ch ? "CURRENT" : "VOLTAGE"),13,protect ? ui.th.accent : dim);
            const auto display = number(ch,setting);
            int selected = panel.digit[ch] + (panel.digit[ch] >= (ch ? 1 : 2));
            for (int j=0;j<(int)display.size();++j) {
                const float px = x+25+17*j;
                const Rect digitBox = R(px-8,y+35,16,32);
                if (!locked && j!=(ch ? 1 : 2) && ui.button(id+"-digit"+std::to_string(j),digitBox,"",BTN_FLAT)) {
                    panel.digit[ch] = j-(j>(ch ? 1 : 2));
                    panel.focus=ch;
                    panel.lastEdit=now;
                }
                const bool active = j==selected && !locked && (panel.focus!=ch || (now-panel.lastEdit)%1000<740);
                if (active)
                    g.fillRoundRect(digitBox,3*s,ui.th.accent);
                g.text({left+px*s,top+(y+51)*s},display.substr(j,1),23*s,active ? ui.th.accentText : ink,1,FONT_MONO);
            }
            label(x+110,y+51,unit,16,dim);
            const bool startedOnDial = dist(in.pressPos,center)<=48*s;
            const bool pressed = in.released && startedOnDial && overKnob;
            const auto hover = ui.transition(id+"-dial",(!locked || ch) && (overKnob || panel.dial==ch));
            g.fillCircle(center,45*s,mixColor(rgba(78,88,100),ui.th.accent,hover));
            g.fillCircle(center,40*s,rgba(42,50,61));
            for (int j=0;j<24;++j) {
                const float a = j*0.26179939f;
                Vec2 u = {std::cos(a),std::sin(a)};
                g.line(center+u*(35*s),center+u*(40*s),1.6f*s,muted);
            }
            const float angle = (float)std::fmod(setting/step,24.)*0.26179939f;
            const Vec2 u{std::sin(angle),-std::cos(angle)};
            g.line(center+u*(14*s),center+u*(33*s),4*s,ch ? green : red);
            if (ch && startedOnDial && overKnob) holdMeter(knob);
            if (ch && startedOnDial && overKnob && hold(knob,pressed)) setPartProp(pid,"panelLock",locked ? "Off" : "On");
            else if (pressed && !locked && panel.dial==ch && !panel.dragged && !panel.longPress) {
                if (panel.focus == ch) panel.digit[ch] = (panel.digit[ch]+1)%4;
                panel.focus = ch;
                panel.lastEdit = now;
            }
            if (ui.button(id+"-",R(x+14,y+76,56,34),"−",BTN_NORMAL,false,!locked)) --ticks;
            if (ui.button(id+"+",R(x+77,y+76,56,34),"+",BTN_NORMAL,false,!locked)) ++ticks;
            if (!in.down && panel.dial == ch) panel.dial = -1;
            if (ticks && !locked && panel.dial != ch) {
                setting = std::clamp(original + step*ticks,0.,ch ? 6. : 32.);
                if (setting != original) setPartProp(pid,key,number(ch,setting) + unit);
                if (!protect && setting != original) panel.preset = -1;
                panel.focus = ch;
                panel.lastEdit = now;
            }
            const auto prot = ch ? "OCP" : "OVP";
            const Rect protection = R(x+146,y+76,104,34);
            const bool clicked = ui.button(id+"-protect",protection,prot,enabled[ch] ? BTN_PRIMARY : BTN_NORMAL,protect,!locked);
            if (!locked) {
                holdMeter(protection);
                ui.tooltip(protection,zh ? "短按开关保护，长按设置阈值" : "Press to toggle. Hold to edit the limit.");
            }
            if (!locked && hold(protection,clicked)) {
                panel.protection = panel.focus = ch;
                panel.lastEdit = now;
            } else if (clicked && !panel.longPress) {
                if (protect) panel.protection = panel.focus = -1;
                else setPartProp(pid,ch ? "ocpEnable" : "ovpEnable",enabled[ch] ? "Off" : "On");
            }
            label(x+198,y+51,protect ? (zh ? "编辑中" : "EDIT") : number(ch,threshold[ch])+" "+unit,14,dim,1);

            // Four-digit red/green LED banks, including the decimal point.
            // Show dashes if a result cannot be represented, never a setpoint
            // masquerading as measured output.
            const float led = ch ? 282 : 22;
            const bool edit = !trip && !locked && (protect || panel.focus == ch);
            const auto tone = ch ? green : red;
            label(led,78,ch ? "CURRENT" : "VOLTAGE",13,muted);
            label(led+214,78,trip ? "TRIP" : edit ? (protect ? prot : "SET") : live ? "OUT" : "SET",13,tone,2);
            if (!trip) label(led+213,124,unit,24,tone,2);
            auto reading = number(ch,edit ? setting : actual[ch] == 0 ? 0 : actual[ch]);
            if ((!valid && !edit) || reading.size()!=5 || reading.front()=='-') reading="----";
            // The alarm replaces both four-digit banks until ON/OFF clears it.
            if (trip) reading = !ch ? "-Er " : meter.find("OVP")!=std::string::npos ? "OVP-" : "OCP-";
            constexpr int mask[] = {0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,0x7f,0x6f};
            float dx = led;
            int digit = 0;
            for (char c : reading) {
                if (c=='.') {
                    g.fillCircle(R(dx-3,144,8,8).center(),3.5f*s,tone);
                    dx+=10;
                    continue;
                }
                const int bits = c>='0' && c<='9' ? mask[c-'0'] :
                    c=='E' ? 0x79 : c=='r' ? 0x50 : c=='O' ? 0x3f : c=='C' ? 0x39 :
                    c=='V' ? 0x3e : c=='P' ? 0x73 : c==' ' ? 0 : 0x40;
                const bool blink = edit && digit==panel.digit[ch] && (now-panel.lastEdit)%1000 >= 740;
                auto bar = [&](int bit,float bx,float by,float w,float h) {
                    g.fillRoundRect(R(dx+bx,96+by,w,h),2*s,
                        !blink && (bits & (1<<bit)) ? tone : ch ? rgba(32,53,52) : rgba(54,40,47));
                };
                bar(0,5,0,23,5); bar(1,28,5,5,20); bar(2,28,30,5,20);
                bar(3,5,50,23,5); bar(4,0,30,5,20); bar(5,0,5,5,20); bar(6,5,25,23,5);
                dx+=43;
                ++digit;
            }
        }
        for (int k=0;k<3;++k) {
            const auto n = std::to_string(k+1), key = "m"+n;
            const auto v = bench::setting(props,key+"V",0,0,32), a = bench::setting(props,key+"A",0,0,6);
            const auto text = "M"+n+"  "+number(0,v)+" V  "+number(1,a)+" A";
            const auto rect = R(k*193,322,182,45);
            const bool clicked = ui.button("ps-"+key,rect,"",BTN_NORMAL,panel.preset==k,!locked);
            if (!locked) {
                holdMeter(rect);
                ui.tooltip(rect,zh ? "短按调取，长按保存当前电压与限流" : "Press to recall. Hold to store voltage and current.");
            }
            const bool store = !locked && hold(rect,clicked);
            if (store || (clicked && !panel.longPress)) {
                if (store) setPartProps(pid,{{key+"V",number(0,value[0])+"V"},{key+"A",number(1,value[1])+"A"}});
                else setPartProps(pid,{{"voltage",number(0,v)+"V"},{"limit",number(1,a)+"A"}});
                panel.preset = k;
                panel.stored = store;
                panel.memoryUntil = now+1500;
                panel.protection = panel.focus = -1;
            }
            if (panel.preset==k) g.fillRoundRect(R(k*193+10,324,162,3),s,ui.th.accent);
            g.text(rect.center(),text,13*s,locked ? dim : ink,1,FONT_MONO);
        }
        if (ui.button("ps-out",R(580,322,184,45),trip ? "ON/OFF / RESET" : "ON/OFF",on && !trip ? BTN_PRIMARY : BTN_NORMAL))
            setPartProp(pid,"output",on ? "Off" : "On");
        g.fillRect(R(0,382,764,1),ui.th.border);
        // Software assistance derived from the displayed readings. A rounded
        // zero current does not establish either an open circuit or a load.
        const bool delivering = (cv || cc) && valid && actual[0]>=0 && actual[1]>=0;
        auto metric = [&](float x,const std::string& title,const std::string& result) {
            label(x,402,title,13,dim);
            label(x+224,402,result,14,ink,2);
        };
        metric(0,zh ? "输出功率" : "Output power",
               delivering ? formatSI(actual[0]*actual[1],"W") : "—");
        metric(270,zh ? "负载 V/I" : "Load V/I",
               delivering && actual[1]>0 ? formatSI(actual[0]/actual[1],"Ω") : "—");
        metric(540,zh ? "CV / CC 分界" : "CV / CC crossover",
               value[1]>0 ? formatSI(value[0]/value[1],"Ω") : "—");
        ui.tooltip(R(535,384,229,32),zh ? "理想电阻负载下，低于此阻值将进入恒流模式" :
                                         "For an ideal resistive load, a lower resistance causes current limiting.");
        const char* help = trip ? (zh ? "保护已关断输出。按 ON/OFF 清除报警，排除原因后再按一次恢复输出。" :
                                       "Output tripped. Press ON/OFF to clear the alarm. Correct the cause before enabling output again.") :
            locked ? (zh ? "键盘已锁定。长按电流旋钮解锁，ON/OFF 仍可控制输出。" :
                           "Keypad locked. Hold CURRENT to unlock. ON/OFF still controls the output.") :
            panel.protection>=0 ? (zh ? "正在编辑保护阈值。用对应旋钮调节，再按保护键结束。" :
                                        "Editing the trip threshold. Adjust the matching dial, then press the protection button again.") :
            (zh ? "转动外圈或滚动调节。长按电流旋钮锁定，长按 M1–M3 保存，长按 OVP / OCP 编辑保护阈值。" :
                  "Turn the rim or scroll. Hold CURRENT to lock, M1–M3 to save, or OVP / OCP to edit the trip threshold.");
        label(0,430,help,13,dim);
    });
}
