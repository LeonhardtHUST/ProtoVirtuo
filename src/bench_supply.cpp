#include "app.h"
#include "i18n.h"
#include <cstdio>

// UNI-T UTP1306. See docs/UTP1306.md for front-panel and protection behavior.
#include "bench.h"
#include <memory>

void App::openSupply(int pid) {
    const auto* part = doc.part(pid);
    if (!part || part->type != "utp1306") return;
    struct Panel {
        int digit[2] = {2, 2};
        int protection = -1;
        int preset = -1;
        int focus = -1;
    };
    // UI::drawSheet copies its callback on every frame.
    auto state = std::make_shared<Panel>();
    ui.openSheet("utp1306", "UNI-T   UTP1306    ·    " + part->label, 800, 520, [this, pid, state](Rect body) {
        const auto* p = doc.part(pid);
        if (!p || p->type != "utp1306") { ui.closeSheet(); return; }
        const auto props = p->effectiveProps();
        const bool zh = i18n::lang() == "zh-CN";
        const bool on = p->prop("output") == "On";
        const bool locked = p->prop("panelLock") == "On";
        const auto now = SDL_GetTicks();
        const bool held = now - in.pressTime >= 650;
        const float s = std::min(body.w / 764.f, body.h / 448.f);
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
        if (locked) panel.protection = panel.focus = -1;
        const auto it = sim.meterText.find(pid);
        const std::string meter = simOn && it != sim.meterText.end() ? it->second : "";
        const bool trip = on && meter.rfind("-ER",0) == 0;
        double value[2] = {bench::volts(props), bench::amps(props)};
        const double threshold[2] = {bench::setting(props,"ovp",32,0,32), bench::setting(props,"ocp",6,0,6)};
        const bool enabled[2] = {p->prop("ovpEnable") == "On", p->prop("ocpEnable") == "On"};
        const auto ink = ui.th.text, dim = ui.th.textDim;
        const auto red = rgba(255,95,86), green = rgba(106,239,166), muted = rgba(147,163,180);
        label(0,19,"DC POWER SUPPLY     /     32 V    6 A    192 W",15,dim);
        if (ui.button("ps-run",R(602,0,162,38),tr(simOn ? "tb.stop" : "tb.simulate"), BTN_PRIMARY)) toggleSim();
        g.fillRoundRect(R(0,52,764,117),10*s,rgba(24,32,42));
        const auto mode = !simOn ? "SET" : !on ? "OFF" : trip ? meter : meter.substr(0,2);
        label(742,92,mode,trip ? 23 : 30,trip ? red : green,2);
        label(742,139,locked ? "LOCK" : "OUTPUT",13,locked ? red : muted,2);
        double actual[2] = {value[0],value[1]};
        if (trip) actual[0] = actual[1] = 0;
        else if (on && simOn) std::sscanf(meter.c_str(), "%*s %lfV %lfA", &actual[0], &actual[1]);
        for (int ch=0;ch<2;++ch) {
            const float x = ch ? 302 : 18;
            const auto tone = ch ? green : red;
            const char* unit = ch ? "A" : "V";
            label(x,78,ch ? "CURRENT" : "VOLTAGE",13,muted);
            const auto reading = number(ch, actual[ch]) + " " + unit;
            const float scale = std::min(1.f, 232*s/std::max(1.f,g.textWidth(reading,42*s,FONT_MONO)));
            g.text(R(x,90,245,58).center(),reading,42*s*scale,tone,1,FONT_MONO);
        }
        // Each press selects one of four decimal places. The two encoders
        // remember their positions independently, even when setting a trip.
        for (int ch=0;ch<2;++ch) {
            const float x = ch ? 388 : 0;
            const bool protect = panel.protection == ch;
            const auto key = protect ? (ch ? "ocp" : "ovp") : (ch ? "limit" : "voltage");
            const char* unit = ch ? "A" : "V";
            const double setting = protect ? threshold[ch] : value[ch];
            const float y = 184;
            g.fillRoundRect(R(x,y,376,123),10*s,ui.th.panel2);
            label(x+15,y+20,protect ? (ch ? "OCP" : "OVP") : (ch ? "CURRENT" : "VOLTAGE"),13,protect ? ui.th.accent : dim);
            const auto display = number(ch,setting);
            int selected = panel.digit[ch] + (panel.digit[ch] >= (ch ? 1 : 2));
            for (int j=0;j<(int)display.size();++j) {
                const float px = x+25+17*j;
                const bool active = j == selected && !locked && (panel.focus != ch || now%1000 <= 740);
                if (active)
                    g.fillRoundRect(R(px-8,y+35,16,32),3*s,ui.th.accent);
                g.text({left+px*s,top+(y+51)*s},display.substr(j,1),23*s,active ? ui.th.accentText : ink,1,FONT_MONO);
            }
            label(x+110,y+51,unit,16,dim);
            const std::string id = ch ? "ps-i" : "ps-v";
            Rect knob = R(x+262,y+13,96,96);
            const bool pressed = ui.button(id,knob,"",BTN_FLAT,false,!locked || ch);
            Vec2 center = knob.center();
            g.fillCircle(center,45*s,rgba(78,88,100));
            g.fillCircle(center,40*s,rgba(42,50,61));
            for (int j=0;j<24;++j) {
                const float a = j*0.26179939f;
                Vec2 u = {std::cos(a),std::sin(a)};
                g.line(center+u*(35*s),center+u*(40*s),1.6f*s,muted);
            }
            const double step = std::pow(10., (ch ? 0 : 1) - panel.digit[ch]);
            const float angle = (float)std::fmod(setting/step,24.)*0.26179939f;
            const Vec2 u{std::sin(angle),-std::cos(angle)};
            g.line(center+u*(14*s),center+u*(33*s),4*s,ch ? green : red);
            if (pressed && ch && held) setPartProp(pid,"panelLock",locked ? "Off" : "On");
            else if (pressed && !locked) {
                if (panel.focus == ch) panel.digit[ch] = (panel.digit[ch]+1)%4;
                panel.focus = ch;
            }
            int ticks = 0;
            if (ui.button(id+"-",R(x+14,y+76,56,34),"−",BTN_NORMAL,false,!locked)) --ticks;
            if (ui.button(id+"+",R(x+77,y+76,56,34),"+",BTN_NORMAL,false,!locked)) ++ticks;
            if (!locked && ui.hovered(knob) && in.wheelY) ticks = in.wheelY > 0 ? 1 : -1;
            if (ticks && !locked) {
                setPartProp(pid,key,number(ch,std::clamp(setting + step*ticks,0.,ch ? 6. : 32.)) + unit);
                panel.preset = -1;
                panel.focus = ch;
            }
            const auto prot = ch ? "OCP" : "OVP";
            if (ui.button(id+"-protect",R(x+146,y+76,104,34),prot,BTN_CHIP,enabled[ch],!locked)) {
                if (protect) panel.protection = -1;
                else if (held) panel.protection = panel.focus = ch;
                else setPartProp(pid,ch ? "ocpEnable" : "ovpEnable",enabled[ch] ? "Off" : "On");
            }
            label(x+198,y+51,protect ? (zh ? "编辑中" : "EDIT") : number(ch,threshold[ch])+" "+unit,14,dim,1);
        }
        for (int k=0;k<3;++k) {
            const auto n = std::to_string(k+1), key = "m"+n;
            const auto v = bench::setting(props,key+"V",0,0,32), a = bench::setting(props,key+"A",0,0,6);
            const auto text = "M"+n+"   "+number(0,v)+" V   "+number(1,a)+" A";
            const auto rect = R(k*193,322,182,45);
            if (ui.button("ps-"+key,rect,"",BTN_NORMAL,panel.preset==k,!locked)) {
                if (held) setPartProps(pid,{{key+"V",number(0,value[0])+"V"},{key+"A",number(1,value[1])+"A"}});
                else setPartProps(pid,{{"voltage",number(0,v)+"V"},{"limit",number(1,a)+"A"}});
                panel.preset = k;
                panel.protection = panel.focus = -1;
            }
            g.text(rect.center(),text,13*s,locked ? dim : ink,1,FONT_MONO);
        }
        if (ui.button("ps-out",R(580,322,184,45),trip ? "ON/OFF   ·   RESET" : "ON/OFF",on ? BTN_PRIMARY : BTN_NORMAL))
            setPartProp(pid,"output",on ? "Off" : "On");
        label(0,392,zh ? "按旋钮选位，滚轮或 − / + 调节。长按电流旋钮锁定或解锁。长按 M1–M3 保存，短按调取。" :
                          "Press a dial to select a digit. Scroll or use − / +. Hold CURRENT to lock. Hold M1–M3 to save, tap to recall.",13,dim);
        label(0,421,zh ? "短按 OVP / OCP 开关保护，长按编辑阈值，再按结束。保护触发后按 ON/OFF 清除。" :
                          "Tap OVP / OCP to toggle protection. Hold to edit its threshold, tap to finish. ON/OFF clears a trip.",13,dim);
    });
}
