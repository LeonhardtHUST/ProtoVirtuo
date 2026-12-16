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
        // Isolated exercise from UTP1306S 电压校准, photos on pp. 1–3.
        // Points 0–2 are followed by two OCP presses, then a power cycle.
        bool armed = false;
        int calibration = -1;
        double point[3] = {1,15,31};
        Uint64 flashUntil = 0, restartAt = 0;
    };
    auto state = std::make_shared<Panel>();
    ui.openInstrumentWindow(pid, "utp1306", "UNI-T UTP1306S / " + part->label, 386, 744, [this, pid, state](Rect body) {
        const auto* p = doc.part(pid);
        if (!p || p->type != "utp1306" || readOnly) { ui.closeInstrumentWindow(); return; }
        const auto props = p->effectiveProps();
        const bool zh = i18n::lang() == "zh-CN";
        const bool powered = p->prop("mains") != "Off";
        const bool on = powered && p->prop("output") == "On";
        const bool locked = p->prop("panelLock") == "On";
        const auto now = SDL_GetTicks();
        const bool held = now - in.pressTime >= 650;
        const float s = std::min({ui.s,body.w / 350.f,body.h / 672.f});
        if (s<=0) return;
        const float left = body.center().x - 195*s, top = body.center().y - 360*s;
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
        if ((!powered || on) && panel.calibration>=0) panel = Panel{};
        const bool cal = panel.calibration>=0;
        if (locked && !cal) panel.protection = panel.focus = panel.dial = -1;
        if (!cal && panel.focus != panel.protection && now - panel.lastEdit >= 2000) panel.focus = -1;
        const auto it = sim.meterText.find(pid);
        const std::string meter = simOn && it != sim.meterText.end() ? it->second : "";
        const bool trip = on && meter.rfind("-ER",0) == 0;
        double value[2] = {bench::volts(props), bench::amps(props)};
        const double threshold[2] = {bench::setting(props,"ovp",32,0,32), bench::setting(props,"ocp",6,0,6)};
        const bool enabled[2] = {p->prop("ovpEnable") == "On", p->prop("ocpEnable") == "On"};
        const auto ink = rgba(30,39,47), shell = rgba(240,238,231), edge = rgba(191,186,176);
        const auto red = rgba(255,41,52), green = rgba(37,239,78), white = rgba(255,255,253);
        const auto P = [&](float x,float y){ return Vec2{left+x*s,top+y*s}; };
        // Origin and dimensions follow the 385 x 662 front photograph in
        // section 4.1, including the perspective offset of the protruding posts.
        auto surface = [&](float x,float y,float w,float h,float radius,uint32_t color) {
            g.fillRoundRect(R(x,y,w,h),radius*s,color);
        };
        auto print = [&](float x,float y,const std::string& t,float px,uint32_t color) {
            label(x,y,t,px,color,1);
            label(x+.55f,y,t,px,color,1);
        };
        auto lockMark = [&](float x,float y,float size,uint32_t color,bool open=false) {
            g.arc(P(x,y-size*.2f),size*.26f,180,360,1.8f*s,color);
            g.line(P(x-size*.26f,y-size*.2f),P(x-size*.26f,y),1.8f*s,color);
            if (!open) g.line(P(x+size*.26f,y-size*.2f),P(x+size*.26f,y),1.8f*s,color);
            surface(x-size*.42f,y-size*.06f,size*.84f,size*.52f,1,color);
        };
        surface(31,35,333,585,10,rgba(90,80,62,68));
        surface(29,32,333,585,10,edge);
        surface(29,32,330,581,10,shell);
        surface(32,35,322,576,9,white);
        surface(35,38,319,573,8,rgba(229,226,219));
        auto inset = [&](float y,float h) {
            surface(41,y,305,h,7,edge);
            surface(42,y+2,303,h-1,6,white);
            surface(44,y+3,299,h-4,5,shell);
            g.fillRect(R(46,y+5,2,h-10),rgba(255,255,255,145));
        };
        inset(43,473);
        inset(519,88);
        surface(53,55,284,242,3,rgba(76,84,86));
        surface(80,91,204,192,1,rgba(9,13,14));
        surface(65,64,62,17,1,rgba(215,23,35));
        print(96,72.5f,"UNI-T",15,white);
        label(134,74,"UTP1306S",11,white);
        label(329,74,"DC POWER SUPPLY",12,white,2);
        print(305,162,"V",25,white);
        print(305,260,"A",25,white);

        // A non-latching key is illuminated only by a real setting, a
        // selected preset or the temporary threshold-edit indication.
        auto button = [&](int column,int row,const std::string& title,bool lit,bool active) {
            float x = column ? 165 : 94, y = 349+61*row;
            bool out = column && row==2;
            const Rect hit = R(x-30,y-22,60,44);
            bool hovered = active && ui.hotRect(hit);
            bool pressed = hovered && hit.contains(in.pressPos);
            float z = ui.transition("ut."+title,pressed && in.down);
            uint32_t plastic = out ? rgba(155,175,192) : shell;
            // The calibration photographs show green ON/OFF illumination
            // and blue legends on the selected memory, not a glowing key.
            uint32_t color = mixColor(plastic,white,hovered?.58f:0.f);
            if (lit && column) color = out ? rgba(24,246,126) : rgba(166,236,251);
            surface(x-24,y-13,55,32,8,rgba(86,77,68,35));
            surface(x-26,y-16,52,32,7,rgba(120,123,119));
            surface(x-26,y-15,50,31,7,rgba(189,186,175));
            surface(x-26+z,y-15+z,48,29,6,mixColor(color,white,.5f));
            surface(x-25+z,y-13+z,46,26,5,color);
            print(x-2+z,y+1+z,title,out ? 11 : 14,lit && !column ? rgba(35,46,177) : ink);
            return pressed && in.released;
        };
        // The rear rocker and application actions are outside the case.
        // Latch the held VOLTAGE knob for a single-pointer rear power click.
        if (!powered) {
            const auto knob = R(239,329,76,76);
            const bool released = in.released && knob.contains(in.pressPos) && ui.hovered(knob);
            if (hold(knob,released)) panel.armed = !panel.armed;
            ui.tooltip(knob,zh ? "长按模拟按住 VOLTAGE 开机，再次长按取消" :
                                 "Hold to latch VOLTAGE for power-up. Hold again to cancel.");
        }
        std::string hint;
        if (cal) {
            hint = zh ? "校准演练 / 输出隔离 / " : "Practice / isolated / ";
            if (panel.calibration<3) hint += "M"+std::to_string(panel.calibration+1)+" → OVP";
            else if (panel.calibration<5) hint += "OCP × "+std::to_string(5-panel.calibration);
            else hint += zh ? "关闭背板电源" : "Rear power off";
        } else if (!powered) {
            if (panel.armed) hint = zh ? "已按住 VOLTAGE / 打开背板电源进入演练" : "VOLTAGE held / Power on for practice";
            else if (now<panel.restartAt) hint = (zh ? "演练 / 等待重启 " : "Practice / restart in ")+std::to_string((panel.restartAt-now+999)/1000)+" s";
            else if (panel.restartAt) hint = zh ? "演练 / 重新打开背板电源" : "Practice / power on again";
            else hint = zh ? "长按 VOLTAGE 进入校准演练" : "Hold VOLTAGE for calibration practice";
        }
        if (hint.empty()) g.fillRect(R(22,650,346,1),ui.th.border);
        else label(195,649,hint,12,ui.th.text,1);
        Rect powerSwitch = R(22,658,110,35);
        if (ui.button("ps-mains",powerSwitch,zh ? "背板电源" : "Rear power",BTN_NORMAL,powered)) {
            setPartProps(pid,{{"mains",powered ? "Off" : "On"},{"output","Off"}});
            const bool start = !powered && panel.armed;
            const bool finish = panel.calibration==5;
            panel = Panel{};
            if (start) {
                panel.calibration = panel.focus = 0;
                panel.lastEdit = now;
            }
            if (finish) panel.restartAt = now+30000;
            return;
        }
        ui.tooltip(powerSwitch,zh ? "后面板电源开关。开机时输出保持关闭" :
                                    "Rear power switch. The output is off on power-up.");
        const auto ripple = p->prop("ripple");
        const bool stress = ripple=="100Hz" || ripple=="120Hz";
        const Rect noise = R(140,658,123,35);
        if (ui.button("ps-ripple",noise,std::string(zh ? "纹波 " : "Ripple ") +
                      (stress ? ripple : zh ? "关" : "Off"),BTN_NORMAL,stress,powered && !locked))
            setPartProp(pid,"ripple",!stress ? "100Hz" : ripple=="100Hz" ? "120Hz" : "Off");
        ui.tooltip(noise,zh ? "仿真测试 / 10 mV 或 5 mA RMS 正弦纹波" :
                              "Simulation test / 10 mV or 5 mA RMS sinusoidal ripple");
        if (ui.button("ps-run",R(271,658,97,35),tr(simOn ? "tb.stop" : "tb.simulate"),BTN_NORMAL,simOn)) toggleSim();

        if (!powered) panel.focus = panel.protection = panel.dial = -1;
        const bool live = simOn && on && !trip;
        const bool cv = live && meter.rfind("CV ",0)==0;
        const bool cc = live && meter.rfind("CC ",0)==0;
        if (cv || cal) print(305,131,"CV",15,red);
        if (cc) print(305,228,"CC",15,green);
        if (powered && locked && !cal) lockMark(305,195,18,green);
        const bool controls = powered && !locked && !trip && !cal;
        double actual[2] = {value[0],value[1]};
        if (trip) actual[0] = actual[1] = 0;
        const bool valid = !live || std::sscanf(meter.c_str(), "%*s %lfV %lfA", &actual[0], &actual[1]) == 2;
        if (cal) {
            actual[0] = panel.point[std::min(2,panel.calibration)];
            actual[1] = 2;
        }
        // Each press selects one of four decimal places. The two encoders
        // remember their positions independently, even when setting a trip.
        for (int ch=0;ch<2;++ch) {
            const bool editable = controls || (cal && !ch && panel.calibration<3);
            const bool protect = panel.protection == ch;
            const auto key = protect ? (ch ? "ocp" : "ovp") : (ch ? "limit" : "voltage");
            const char* unit = ch ? "A" : "V";
            const double original = cal ? actual[ch] : protect ? threshold[ch] : value[ch];
            const double step = std::pow(10., (ch ? 0 : 1) - panel.digit[ch]);
            const std::string id = ch ? "ps-i" : "ps-v";
            Rect knob = R(239,ch ? 431 : 329,76,76);
            const bool overKnob = ui.hovered(knob) && dist(in.mouse,knob.center())<=38*s;
            const Vec2 center = knob.center();
            const auto angleAt = [&](Vec2 pt) { return std::atan2(pt.y-center.y,pt.x-center.x); };
            if (editable && in.pressed && overKnob) {
                panel.dial = ch;
                panel.rotary = dist(in.pressPos,center) >= 24*s;
                panel.lastAngle = angleAt(in.pressPos);
                panel.travel = 0;
            }
            if (powered && overKnob && (!cal || editable)) {
                if (locked && !cal) ui.tooltip(knob,zh ? "长按电流旋钮解锁" : "Hold CURRENT to unlock");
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
            if (editable && overKnob && panel.dial != ch)
                ticks = ui.wheelSteps("ps."+std::to_string(pid)+"."+key,knob);
            double setting = std::clamp(original + ticks*step,0.,ch ? 6. : 32.);
            const bool startedOnDial = dist(in.pressPos,center)<=38*s;
            const bool pressed = in.released && startedOnDial && overKnob;
            const float y = ch ? 462 : 360;
            print(277,y-50,ch ? "CURRENT" : "VOLTAGE",12,ink);
            // Tapered black arc, encoder markings and printed press symbol.
            for (int i=0;i<24;++i)
                g.arc(P(277,y),40*s,180+i*7.5f,188+i*7.5f,(2+.27f*i)*s,ink);
            print(233,y+5,"−",15,ink);
            print(320,y+5,"+",15,ink);
            g.line(P(318,y+16),P(330,y+13),1.5f*s,ink);
            g.line(P(320,y+19),P(331,y+16),1.5f*s,ink);
            surface(320,y+22,7,4,1,ink);
            surface(318,y+26,11,2,1,ink);
            if (ch) {
                lockMark(241,509,9,ink);
                lockMark(305,509,9,ink,true);
                print(273,509,"LONG PUSH",8,ink);
            }
            auto stepKey = [&](float x) {
                Rect r = R(x-8,y-7,16,24);
                return editable && in.released && ui.hotRect(r) && r.contains(in.pressPos);
            };
            if (stepKey(233)) --ticks;
            if (stepKey(320)) ++ticks;
            float press = ui.transition(id+"-dial",startedOnDial && overKnob && in.down && !panel.dragged);
            Vec2 face = center+Vec2{0,(2-press*2)*s};
            g.fillCircle(face+Vec2{4*s,3*s},35*s,rgba(76,67,52,47));
            g.fillCircle(P(277,y),34*s,rgba(192,191,184));
            g.fillCircle(face,32*s,rgba(221,219,213));
            // The white cap has radial flutes, not a pointer or scale ticks.
            float angle = float(std::fmod(setting/step,24.)*.26179939);
            for (int j=0;j<14;++j) {
                float a = angle+j*.448799f;
                Vec2 u{std::cos(a),std::sin(a)};
                g.line(face+u*(24*s),face+u*(30*s),4*s,
                       mixColor(white,edge,.5f+.25f*(u.x+u.y)));
            }
            g.fillCircle(face,26*s,shell);
            g.arc(face,25*s,150,315,2*s,white);
            g.arc(face,24*s,0,150,1.5f*s,edge);
            g.fillCircle(face,19*s,rgba(226,224,217));
            g.arc(face,19*s,190,300,s,rgba(200,199,195));
            g.arc(face,19*s,345,500,s,white);
            if (ch && !cal && powered && !trip && startedOnDial && overKnob && hold(knob,pressed)) {
                setPartProp(pid,"panelLock",locked ? "Off" : "On");
                panel.focus = panel.protection = panel.dial = -1;
            } else if (pressed && editable && panel.dial==ch && !panel.dragged && !panel.longPress) {
                if (panel.focus == ch) panel.digit[ch] = (panel.digit[ch]+1)%4;
                panel.focus = ch;
                panel.lastEdit = now;
            }
            if (!in.down && panel.dial == ch) panel.dial = -1;
            if (ticks && editable && panel.dial != ch) {
                setting = std::clamp(original + step*ticks,0.,ch ? 6. : 32.);
                if (cal) panel.point[panel.calibration] = setting;
                else if (setting != original) setPartProp(pid,key,number(ch,setting) + unit);
                if (!protect && setting != original) panel.preset = -1;
                panel.focus = ch;
                panel.lastEdit = now;
            }
            const auto prot = ch ? "OCP" : "OVP";
            const Rect protection = R(135,327+61*ch,60,44);
            const bool advance = cal && panel.calibration<5 && (ch ? panel.calibration>=3 : panel.calibration<3);
            const bool clicked = button(1,ch,prot,powered && !cal && (enabled[ch] || (protect && (now/400)%2)),controls || advance);
            if (advance && clicked && now>=panel.flashUntil) {
                ++panel.calibration;
                panel.lastEdit = now;
                if (panel.calibration==3) panel.flashUntil = now+160;
            }
            if (controls) {
                ui.tooltip(protection,std::string(prot)+"  "+number(ch,threshold[ch])+unit+
                           (zh ? "  短按开关保护，长按设置阈值" : "  Press to toggle. Hold to edit."));
                if (hold(protection,clicked)) {
                    panel.protection = panel.focus = ch;
                    panel.lastEdit = now;
                } else if (clicked && !panel.longPress) {
                    if (protect) panel.protection = panel.focus = -1;
                    else setPartProp(pid,ch ? "ocpEnable" : "ovpEnable",enabled[ch] ? "Off" : "On");
                }
            }

            if (!powered || (cal && now<panel.flashUntil)) continue;
            const bool edit = editable && (protect || panel.focus == ch);
            auto reading = number(ch,edit ? setting : actual[ch] == 0 ? 0 : actual[ch]);
            if ((!valid && !edit) || reading.size()!=5 || reading.front()=='-') reading="----";
            if (trip) reading = !ch ? "-Er-" : meter.find("OVP")!=std::string::npos ? " OVP" : " OCP";
            // Seven beveled, inclined segments per digit. Decimal positions
            // differ between the 32.00 V and 6.000 A banks.
            const float dy = ch ? 204 : 112;
            const auto tone = ch ? green : red;
            constexpr int mask[] = {0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,0x7f,0x6f};
            int digit = 0;
            for (char c : reading) {
                if (c=='.') {
                    surface(91+42*digit,dy+57,6,5,1,tone);
                    continue;
                }
                const int bits = c>='0' && c<='9' ? mask[c-'0'] :
                    c=='E' ? 0x79 : c=='r' ? 0x50 : c=='O' ? 0x3f : c=='C' ? 0x39 :
                    c=='V' ? 0x3e : c=='P' ? 0x73 : c==' ' ? 0 : 0x40;
                float dx = 100+digit*42;
                Rect field = R(dx-3,dy-7,42,78);
                if (editable && in.released && ui.hovered(field) && field.contains(in.pressPos)) {
                    panel.digit[ch] = digit;
                    panel.focus = ch;
                    panel.lastEdit = now;
                }
                const bool blink = edit && digit==panel.digit[ch] && (now-panel.lastEdit)%1000>=740;
                auto bar = [&](int bit,float bx,float by,bool vertical) {
                    if (blink || !(bits & (1<<bit))) return;
                    auto point = [&](float along,float across) {
                        float u = bx+(vertical ? across : along), v = by+(vertical ? along : across);
                        return P(dx+u+(.1f*(62-v)),dy+v);
                    };
                    const float len = vertical ? 28 : 25;
                    g.fillConvex({point(0,3),point(3,0),point(len-3,0),point(len,3),point(len-3,6),point(3,6)},tone);
                };
                bar(0,3,0,false); bar(1,25,3,true); bar(2,25,31,true);
                bar(3,3,56,false); bar(4,0,31,true); bar(5,0,3,true); bar(6,3,28,false);
                ++digit;
            }
        }
        for (int k=0;k<3;++k) {
            const auto n = std::to_string(k+1), key = "m"+n;
            const auto v = bench::setting(props,key+"V",0,0,32), a = bench::setting(props,key+"A",0,0,6);
            const auto rect = R(64,327+61*k,60,44);
            const int selected = cal ? std::min(2,panel.calibration) : panel.preset;
            const bool clicked = button(0,k,"M"+n,powered && selected==k,controls);
            if (!controls) continue;
            const std::string msg = panel.preset==k && now<panel.memoryUntil ?
                (panel.stored ? (zh ? "已保存" : "Saved") : (zh ? "已调取" : "Recalled")) :
                (zh ? "短按调取，长按保存" : "Press to recall. Hold to store.");
            ui.tooltip(rect,"M"+n+"   "+number(0,v)+" V   "+number(1,a)+" A   "+msg);
            const bool store = hold(rect,clicked);
            if (store || (clicked && !panel.longPress)) {
                if (store) setPartProps(pid,{{key+"V",number(0,value[0])+"V"},{key+"A",number(1,value[1])+"A"}});
                else setPartProps(pid,{{"voltage",number(0,v)+"V"},{"limit",number(1,a)+"A"}});
                panel.preset = k;
                panel.stored = store;
                panel.memoryUntil = now+1500;
                panel.protection = panel.focus = -1;
            }
        }
        if (button(1,2,"ON/OFF",cal || (on && !trip),powered && !cal)) {
            setPartProp(pid,"output",on ? "Off" : "On");
            panel.focus = panel.protection = -1;
        }
        if (trip) ui.tooltip(R(135,449,60,44),zh ? "按 ON/OFF 清除保护报警" : "Press ON/OFF to reset the trip");

        // The green binding post is protective earth, never a jumper to COM.
        print(115,532,"+",16,ink);
        print(157,532,"32V/6A",11,ink);
        print(194,532,"−",16,ink);
        print(272,532,"GND",13,ink);
        g.fillConvex({P(145,603),P(154,588),P(163,603)},ink);
        g.fillConvex({P(148,601),P(154,591),P(160,601)},rgba(255,181,44));
        print(154,598,"!",9,ink);
        g.line(P(299,576),P(310,576),2*s,ink);
        g.line(P(310,576),P(310,585),2*s,ink);
        for (int j=0;j<3;++j) g.line(P(304+2*j,585+3*j),P(316-2*j,585+3*j),2*s,ink);
        for (int k=0;k<3;++k) {
            float x = 114+79*k;
            auto color = k==0 ? rgba(205,26,39) : k==1 ? rgba(32,34,35) : rgba(24,121,90);
            g.fillCircle(P(x+2,577),32*s,rgba(0,0,0,38));
            g.fillCircle(P(x,575),31*s,color);
            g.arc(P(x,575),28*s,185,305,2*s,mixColor(color,white,.32f));
            Vec2 face = P(x-7+k*3,615);
            g.line(P(x,581),face,51*s,edge);
            g.line(P(x-2,581),face-Vec2{2*s,0},46*s,shell);
            for (int j=-2;j<=2;++j) {
                float off = 9*j*s;
                g.line(P(x+9*j,581),face+Vec2{off,0},4*s,j<0 ? white : rgba(221,217,207));
            }
            g.fillCircle(face,25*s,shell);
            g.arc(face,24*s,200,320,2*s,white);
            g.fillCircle(face,16*s,rgba(183,170,144));
            g.fillCircle(face,14*s,rgba(46,44,41));
            g.arc(face,12*s,30,160,3*s,rgba(102,97,87));
            ui.tooltip(R(x-32,548,64,92),k==2 ? (zh ? "机壳保护地，仿真中未接入电路" : "Chassis earth, not modeled") :
                       k ? (zh ? "黑色负端 / COM" : "Negative output / COM") : (zh ? "红色正端 / +" : "Positive output / +"));
        }
        if (cal) {
            ui.tooltip(R(53,91,284,206),zh ? "仅演练校准按键和显示。输出断开，不写入校准数据" :
                      "Display practice only. Output isolated. No calibration data written.");
        } else if (powered) {
            const bool delivering = (cv || cc) && valid && actual[0]>=0 && actual[1]>=0;
            const std::string mode = trip ? meter : meter.rfind("EXT ",0)==0 ? "EXT" :
                                     live ? (cv ? "CV" : cc ? "CC" : "—") : "SET";
            const std::string watts = delivering ? formatSI(actual[0]*actual[1],"W") : "—";
            const std::string load = delivering && actual[1]>0 ? formatSI(actual[0]/actual[1],"Ω") : "—";
            const std::string crossover = value[1]>0 ? formatSI(value[0]/value[1],"Ω") : "—";
            ui.tooltip(R(53,91,284,206),mode+"   P "+watts+"   V/I "+load+"   CV/CC "+crossover);
        }
    });
}
