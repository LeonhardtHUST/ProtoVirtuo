#pragma once
#include "ui.h"
#include <array>
#include <cmath>
#include <functional>

// Normalized to the 1037 × 543 front photograph, EN01J fig. 1-2.
// Coordinates refer to the physical controls and their engraved captions.
// The LCD has its own logical 480 × 272 coordinate system (fig. 1-4).
namespace sdg {
struct Face {
    UI& ui;
    Gfx& g;
    Rect body;
    float s;
    bool consumeKeys=false;
    std::function<void()> onKey{};
    static constexpr uint32_t dark = rgba(32,33,32), plastic = rgba(224,221,217);
    static constexpr uint32_t soft = rgba(187,205,223), lit = rgba(186,241,116);
    static constexpr uint32_t white = rgba(255,255,255), black = rgba(0,0,0);
    static constexpr uint32_t green = rgba(5,182,52), yellow = rgba(255,190,0), blue = rgba(0,151,214);

    Rect r(float x,float y,float w=0,float h=0) const {
        return {body.x+x*s,body.y+y*s,w*s,h*s};
    }
    Rect lcd(float x,float y,float w=0,float h=0) const {
        return r(152+x*406/480,167+y*241/272,w*406/480,h*241/272);
    }
    void label(float x,float y,const std::string& t,float size,uint32_t c,int align=1,float maxW=0) {
        float px = s*size;
        if (maxW>0) px *= std::min(1.f,maxW*s/std::max(1.f,g.textWidth(t,px)));
        g.text(r(x,y).center(),t,px,c,align);
    }
    void txt(float x,float y,const std::string& t,float size=17,uint32_t c=white,int align=0,float maxW=0) {
        label(152+x*406/480,167+y*241/272,t,size*.88f,c,align,maxW*406/480);
    }
    void frame() {
        const uint32_t rubber = rgba(94,96,107);
        for (float x : {36.f,1000.f}) {
            g.fillRoundRect(r(x-26,190,52,155),25*s,rgba(67,65,66));
            g.fillRoundRect(r(x-20,192,38,141),18*s,rgba(100,99,103));
        }
        g.fillRoundRect(r(173,30,692,60),16*s,rgba(193,190,190));
        g.fillRoundRect(r(51,61,930,448),48*s,rgba(100,100,103));
        g.fillRoundRect(r(78,102,880,380),24*s,rgba(173,170,168));
        g.fillRoundRect(r(83,107,870,370),21*s,plastic);
        for (int i=0;i<4;++i) {
            auto point = [&](float x,float y) { return r(i%2?1037-x:x,i/2?582-y:y).center(); };
            g.fillPoly({point(40,159),point(40,111),point(49,85),point(69,68),point(95,61),
                        point(177,61),point(302,82),point(302,105),point(103,105),point(80,114),point(74,157)},rubber);
            g.fillPoly({point(44,149),point(50,103),point(74,80),point(176,76),point(282,96),point(100,96),
                        point(75,104),point(62,149)},rgba(126,129,141));
            g.fillRoundRect(r(i%2?743:172,i/2?498:7,122,i/2?31:30),10*s,rgba(139,141,152));
        }
        // Plain captions with common baselines and explicit column bounds.
        label(137,138,"SIGLENT",21,dark,0,102);
        label(251,131,"SDG1032X",15,dark,0,145);
        label(251,146,"Function/Arbitrary Waveform Generator",10,dark,0,204);
        label(554,131,"30 MHz",13,dark,2,87);
        label(554,146,"150 MSa/s",12,dark,2,87);
        g.fillRoundRect(r(132,157,439,266),8*s,rgba(200,197,194));
        g.fillRoundRect(r(147,163,415,249),5*s,dark);
        g.fillRect(lcd(0,0,480,272),black);
        g.strokeRoundRect(r(579,139,365,309),11*s,1.6f*s,rgba(182,179,178));
        g.fillRoundRect(r(589,151,162,168),8*s,rgba(195,193,191));
        g.fillRoundRect(r(587,330,163,114),8*s,rgba(156,154,153));
        g.fillRoundRect(r(94,218,32,66),3*s,dark);
        g.strokeRect(r(97,221,26,60),3*s,rgba(184,170,155));
        g.fillRect(r(113,226,7,50),rgba(232,226,216));
        g.line(r(110,297).center(),r(110,327).center(),1.4f*s,rubber);
        g.fillConvex({r(110,293).center(),r(107,299).center(),r(113,299).center()},rubber);
        g.fillCircle(r(110,326).center(),3*s,rubber);
        g.polyline({r(103,303).center(),r(103,310).center(),r(110,317).center()},1.5f*s,rubber);
        g.polyline({r(117,300).center(),r(117,305).center(),r(110,312).center()},1.5f*s,rubber);
        g.fillRect(r(115,298,4,4),rubber);
        g.fillCircle(r(103,302).center(),2*s,rubber);
        label(815,266,"Backspace",11,dark,1,59);
        auto power = r(111,445).center();
        g.strokeCircle(power,9*s,1.5f*s,rgba(90,89,88));
        g.fillRect(r(107,432,8,8),plastic);
        g.fillRect(r(110,433,2,12),rgba(90,89,88));
        for (int k=0;k<2;++k) {
            float x = k?894:798;
            auto ring = k?rgba(235,209,0):rgba(58,128,14);
            label(k?929:763,362,k?"2":"1",17,dark);
            g.fillRoundRect(r(x-26,321,52,49),10*s,ring);
            const auto c = r(x,406).center();
            g.fillCircle(c,47*s,ring);
            g.fillCircle(c,43*s,rgba(198,195,190));
            g.fillCircle(c,33*s,rgba(179,176,172));
            g.fillRect(r(x-6,378,12,56),rgba(102,94,90));
            g.fillCircle(c,23*s,rgba(80,73,65));
            g.fillCircle(c,20*s,rgba(234,231,225));
            g.fillCircle(c,16*s,rgba(134,128,123));
            g.fillCircle(c,12*s,rgba(247,246,241));
            g.fillCircle(c,5*s,rgba(171,128,76));
            g.fillCircle(c,3*s,rgba(61,50,38));
        }
    }
    bool key(float x,float y,float w,float h,const std::string& t="",uint32_t color=plastic,
             float px=13,const std::string& second="") {
        const auto hit = r(x-w/2-2,y-h/2-3,w+4,h+6);
        const bool over = ui.hotRect(hit), pressed = over && hit.contains(ui.in->pressPos);
        const float d = pressed && ui.in->down ? 2 : 0;
        g.fillRoundRect(r(x-w/2+2,y-h/2-1,w+8,h+6),8*s,rgba(28,26,28,42));
        g.fillRoundRect(r(x-w/2-2,y-h/2-2,w+6,h+5),7*s,rgba(103,99,96));
        g.fillRoundRect(r(x-w/2,y-h/2+d,w,h),6*s,over?mixColor(color,white,.23f):color);
        g.strokeRoundRect(r(x-w/2+1,y-h/2+d+1,w-2,h-2),5*s,s,mixColor(color,white,.48f));
        label(x,y+d-(second.empty()?0:5),t,px,dark,1,w-4);
        if (!second.empty()) label(x,y+d+5,second,px,dark,1,w-4);
        if (!pressed || !ui.in->released) return false;
        if (onKey) onKey();
        return !consumeKeys;
    }
    // EN01J figs. 2-54, 2-55. No serial or hardware revision is assigned
    // to a simulated generator. The counter belongs to this panel instance.
    void info(int starts,bool zh) {
        g.fillRect(lcd(0,0,480,272),black);
        const char* labels[]={"Startup Times","Software Version","Hardware Version","Product Type","Serial No"};
        const char* cn[]={"开机次数","软件版本","硬件版本","产品型号","序列号"};
        const std::string values[]={std::to_string(starts),"—","—","SDG1032X","—"};
        for (int i=0;i<5;++i) {
            txt(75,43+i*30,zh?cn[i]:labels[i],17,white,0,209);
            txt(300,43+i*30,values[i],17,white,0,167);
        }
        txt(240,218,zh?"按任意功能键退出":"Press any function key to exit",17,rgba(255,65,65),1,460);
    }
    void help(int index,bool reading,bool zh) {
        struct Topic { const char* title; const char* cn; const char* guide; const char* translation; };
        // The manual counts ten topics, but only nine titles are visible.
        constexpr Topic topics[]={
            {"System information","系统信息","Utility > System > Page 1/2 > System Info\nPress a function key to exit.","辅助功能 > 系统 > 第 1 页 > 系统信息\n按功能键退出。"},
            {"Generating a standard waveform","产生标准波形","Choose a channel with Ch1/Ch2.\nPress Waveforms and select a shape.\nUse Parameter to set frequency and amplitude.\nPress the channel Output key to start.","按 Ch1/Ch2 选择通道。\n按 Waveforms 选择波形。\n按 Parameter 设置频率和幅度。\n按对应通道的 Output 开始输出。"},
            {"Generating an arbitrary waveform","产生任意波形","Waveforms > Page 1/2 > Arb\nOpen Arb Type and select a waveform.\nUse Arb Mode to switch DDS and TrueArb.","Waveforms > 第 1 页 > 任意波\n在任意波类型中选波形。\n在任意波模式中切换 DDS 和 TrueArb。"},
            {"Generating a modulated waveform","产生调制波形","Select the carrier waveform first.\nPress Mod and choose Type.\nSet the internal source and modulation values.\nPress Mod again to stop modulation.","先设置载波。按 Mod 选择调制类型。\n设置内部调制源和调制参数。\n再次按 Mod 退出调制。"},
            {"Sweep function","扫频","Press Sweep and set the sweep time.\nSelect start and stop frequencies.\nPage 1/2 opens type and direction controls.","按 Sweep 设置扫频时间。\n选择起始和终止频率。\n翻页设置类型和方向。"},
            {"Burst function","脉冲串","Press Burst and set the cycle count.\nSet the burst period and starting phase.\nPress Burst again for continuous output.","按 Burst 设置周期数。\n设置脉冲串周期和起始相位。\n再次按 Burst 恢复连续输出。"},
            {"Store/Recall","存储与调用","Press Store/Recall and choose the file type.\nSave or recall a state or arbitrary waveform.\nLocal files last until the panel is closed.","按 Store/Recall 选择文件类型。\n保存或调取状态或任意波形。\n仿真文件在面板关闭后失效。"},
            {"Synchronizing multiple instruments","多机同步","Multiple instruments require a shared clock.\nExternal clock input is not simulated.","多机同步需要共用时钟。\n当前未模拟外部时钟输入。"},
            {"Restoring factory settings","恢复出厂设置","Utility > System > Set To Default\nLanguage and PowerOn settings are retained.","辅助功能 > 系统 > 设为出厂值\n语言和开机设置将保留。"},
            {"—","—","This topic is not shown in the manual.","手册截图未显示此项内容。"}
        };
        g.fillRect(lcd(0,0,480,230),black);
        g.fillRect(lcd(0,0,480,24),rgba(128,128,128));
        auto title=[&](int i){return std::to_string(i+1)+". "+(zh?topics[i].cn:topics[i].title);};
        if (reading) {
            txt(6,12,title(index),16,white,0,468);
            const std::string body=zh?topics[index].translation:topics[index].guide;
            size_t start=0;
            for (int y=42;start<body.size();y+=24) {
                auto next=body.find('\n',start);
                txt(9,y,body.substr(start,next-start),16,white,0,462);
                if (next==std::string::npos) break;
                start=next+1;
            }
        } else {
            txt(5,12,zh?"选中主题后按选择":"Highlight a topic and press Select",16);
            const int first=std::max(0,index-8);
            g.strokeRect(lcd(1,27,478,201),s,rgba(75,75,75));
            for (int i=0;i<9;++i) {
                if (i+first==index) g.fillRect(lcd(3,29+22*i,474,21),blue);
                txt(5,39+22*i,title(i+first),16,white,0,469);
            }
        }
    }
    void screenTest(int index) {
        constexpr uint32_t colors[]={rgba(0,0,255),rgba(255,0,0),rgba(0,255,0),white,black};
        g.fillRect(lcd(0,0,480,272),colors[index]);
        const auto fg=index==4?white:black;
        txt(0,128,"Screen Test:",18,fg);
        txt(0,157,"Please press '7' key to continue,press '8' key to exit.",18,fg,0,478);
    }
    void keyTest(bool leds,int selected,int count) {
        g.fillRect(lcd(0,0,480,272),black);
        txt(6,8,leds?"LED test: Please press '7' key to continue,press '8' key to exit.":
            "Keytest: Please press '8' key three times to exit.",18,rgba(255,255,0),0,471);
        auto color=[&](int key){return key==selected?blue:white;};
        auto button=[&](int key,float x,float y,float w) {
            const float a=x-w/2, b=x+w/2;
            g.fillConvex({lcd(a+4,y-10).center(),lcd(b-4,y-10).center(),lcd(b,y-6).center(),
                          lcd(b,y+6).center(),lcd(b-4,y+10).center(),lcd(a+4,y+10).center(),
                          lcd(a,y+6).center(),lcd(a,y-6).center()},color(key));
        };
        for (int i=0;i<18;++i) button(i,50+76*(i%3),32+28*(i/3),i<12?36:46);
        button(18,50,201,46); button(19,201,201,46);
        button(22,308,210,46); button(23,394,210,46);
        for (int i=0;i<6;++i) button(i+24,34+81*i,262,46);
        for (int i=0;i<4;++i) {
            float x=i<2?(i?400:305):(i==3?425:280);
            float y=i<2?160:86;
            g.fillConvex({lcd(x,y).center(),lcd(x+(i%2?-25:25),y-18).center(),
                          lcd(x+(i%2?-25:25),y+18).center()},color(i<2?20+i:28+i));
        }
        g.fillCircle(lcd(354,86).center(),31*s,color(32));
        if (!leds) txt(354,86,std::to_string(count),17,rgba(255,0,0),1,55);
    }
    void dial(float rotation) {
        auto c = r(847,205).center();
        g.fillCircle(r(853,208).center(),59*s,rgba(60,54,50,45));
        g.fillCircle(c,57*s,rgba(170,168,166));
        g.fillCircle(c,55*s,rgba(201,199,196));
        g.fillCircle(c,50*s,rgba(228,225,220));
        for (int j=0;j<16;++j) {
            const auto a = rotation+j*.3926991f;
            Vec2 v(std::sin(a),-std::cos(a));
            g.line(c+v*(39*s),c+v*(52*s),4*s,rgba(182,180,175));
            g.line(c+v*(40*s),c+v*(48*s),1.4f*s,white);
        }
        for (int j=-4;j<=4;++j) {
            const auto a = j*.21f;
            g.fillCircle(c+Vec2(std::cos(a),std::sin(a))*(64*s),3*s,rgba(113,113,114));
            g.fillCircle(c+Vec2(-std::cos(a),std::sin(a))*(64*s),3*s,rgba(113,113,114));
        }
    }
};
} // namespace sdg
