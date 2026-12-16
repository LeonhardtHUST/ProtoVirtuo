// TBS1000B 077-0886-02 pp. 15, 85-86, 95, 108-110.
// V4.06 tekapp menu strings 0x28c584..., 0x2950a4...; the Help pane
// follows the TBS1000B series data sheet's Automatic Measurements screen.
#pragma once
#include "gfx.h"
#include "partlib.h"
#include "tek_menu.h"
#include <ctime>
#include <map>

namespace tek {

struct Utility {
    int printAction = 1, imageFormat = 0, layout = 0;
    bool inkSaver = false;
    bool dots = false, xy = false;
    int persistence = 0, backlight = 100;
    std::string language = "English";
    bool chinese() const { return language=="简体中文"; }
    void defaultDisplay() {
        dots = xy = false;
        persistence = 0;
        backlight = 100;
    }
    void home() { page = Main; }

    // Translate a display copy only. Choice values double as property keys.
    std::string localized(const std::string& en) const {
        if (!chinese()) return en;
        static const std::map<std::string,std::string> labels{
            {"Trigger","触发"},{"Autoset","自动设置"},{"Autorange","自动量程"},{"Help","帮助"},
            {"Measure","测量"},{"Cursor","光标"},{"Display","显示"},{"Acquire","采集"},
            {"Save/Recall","保存/记录"},{"Save All","全部保存"},{"Save Image","保存图像"},
            {"Save Setup","保存设置"},{"Recall Setup","调出设置"},{"Save Waveform","保存波形"},
            {"Recall Waveform","调出波形"},{"Function","函数"},{"Utility","辅助功能"},
            {"Data Logging","数据记录"},{"Limit Test","极限测试"},{"Options","选项"},
            {"Counter","计数器"},{"Ch1 Trigger","通道 1 触发"},{"Ch2 Trigger","通道 2 触发"},
            {"Source1","信源 1"},{"Source2","信源 2"},{"Type1","类型 1"},{"Type2","类型 2"},
            {"Stop","停止"},{"None","无"},{"Duration","持续时间"},{"Compare To","比较对象"},
            {"Run/Stop Test","运行/停止测试"},{"Template Setup","模板设置"},{"Action on Violation","违规操作"},
            {"Stop After","停止条件"},{"V Limit","垂直极限"},{"H Limit","水平极限"},
            {"Apply Template","应用模板"},{"Destination","目标"},{"Display Template","显示模板"},
            {"Dual Ref","双参考"},{"Save First","保存第一条"},{"Save Second","保存第二条"},
            {"Waveforms","波形数"},{"Violations","违规次数"},{"Manual","手动"},
            {"Change Folder","切换文件夹"},{"New Folder","新建文件夹"},{"Delete","删除"},
            {"Rename","重命名"},{"Confirm Delete","确认删除"},{"Update Firmware","更新固件"},
            {"Yes","是"},{"No","否"},{"Cancel","取消"},{"Enter Character","输入字符"},
            {"Delete Character","删除字符"},{"Backspace","退格"},{"Clear Name","清除名称"},
            {"Print","打印"},{"Error Log","错误日志"},{"File Utilities","文件功能"},
            {"Format","格式"},{"Probe Check","探头检查"},{"Ref","参考"},{"TrendPlot","趋势图"},
            {"Action","操作"},{"Save","保存"},{"Recall","调出"},{"Recall From","调出自"},
            {"Save To","保存到"},{"Setup","设置"},{"File","文件"},{"To","到"},{"Print Button","打印按钮"},
            {"Prints","打印"},{"File Format","文件格式"},{"Select Folder","选择文件夹"},
            {"Coupling","耦合"},{"AC","交流"},{"DC","直流"},{"GND","接地"},{"BW Limit","带宽限制"},
            {"Off","关闭"},{"On","开启"},{"Volts/Div","伏/格"},{"Coarse","粗调"},{"Fine","细调"},
            {"Attenuation","衰减"},{"Scale","标度"},{"Invert","反相"},{"Current","电流"},{"Voltage","电压"},
            {"Probe","探头"},{"Source","信源"},{"Sources","信源"},{"Type","类型"},{"Time","时间"},
            {"Cursor 1","光标 1"},{"Cursor 2","光标 2"},{"Sample","采样"},{"Peak Detect","峰值检测"},
            {"Average","平均值"},{"Averages","平均次数"},{"Measure Gating","测量选通"},{"Snapshot","快照"},
            {"Period","周期"},{"Frequency","频率"},{"DelayRR","延迟 RR"},{"DelayFF","延迟 FF"},
            {"DelayRF","延迟 RF"},{"DelayFR","延迟 FR"},{"Rise Time","上升时间"},{"Fall Time","下降时间"},
            {"Pos Duty","正占空比"},{"Neg Duty","负占空比"},{"Pos Width","正脉宽"},{"Neg Width","负脉宽"},
            {"Burst Width","突发宽度"},{"Phase","相位"},{"Pos Overshoot","正过冲"},{"Neg Overshoot","负过冲"},
            {"Peak-Peak","峰峰值"},{"Amplitude","幅度"},{"High","高"},{"Low","低"},{"Maximum","最大值"},
            {"Minimum","最小值"},{"Mean","平均值"},{"Cycle Mean","周期平均"},{"RMS","均方根"},
            {"Cycle RMS","周期均方根"},{"Rise Edge Cnt","上升边沿计数"},{"Fall Edge Cnt","下降边沿计数"},
            {"Pos Pulse Cnt","正脉冲计数"},{"Neg Pulse Cnt","负脉冲计数"},{"Area","面积"},
            {"Cycle Area","周期面积"},{"Cursor Mean","光标平均"},{"Cursor RMS","光标均方根"},
            {"Run","运行"},{"Back","返回"},{"Operation","运算"},{"Position","位置"},{"Math","数学"},
            {"Source Wfm","源波形"},{"Window","窗口"},{"FFT Zoom","FFT 缩放"},{"Zoom","缩放"},
            {"Rectangular","矩形"},{"Flattop","平顶"},{"Hanning","汉宁"},{"Empty","空"},
            {"Edge","边沿"},{"Video","视频"},{"Pulse","脉冲"},{"Pulse Width","脉宽"},{"When","条件"},
            {"Polarity","极性"},{"Positive","正"},{"Negative","负"},{"Slope","斜率"},{"Rising","上升"},
            {"Falling","下降"},{"Mode","模式"},{"Auto","自动"},{"Normal","正常"},{"Holdoff","释抑"},
            {"Noise Reject","噪声抑制"},{"HF Reject","高频抑制"},{"LF Reject","低频抑制"},
            {"- more -","更多"},{"page 1 of 2","1 / 2"},{"page 2 of 2","2 / 2"},
            {"Vertical & Horizontal","垂直和水平"},{"Vertical","垂直"},{"Horizontal","水平"},
            {"Multi Cycle","多周期"},{"Single Cycle","单周期"},{"Rising Edge","上升沿"},{"Falling Edge","下降沿"},
            {"Undo","撤销"},{"Use multipurpose knob to select measurement type.","使用多功能旋钮选择测量类型。"},
            {"Sample mode at this time base","当前时基使用采样模式"}
        };
        auto it = labels.find(en);
        return it==labels.end()?en:it->second;
    }
    void localize(Menu& m) const {
        if (!chinese()) return;
        m.title = localized(m.title);
        m.caption = localized(m.caption);
        m.prompt = localized(m.prompt);
        for (auto& row:m.rows) {
            row.label = localized(row.label);
            row.value = localized(row.value);
        }
        for (auto& s:m.choices) s = localized(s);
    }

private:
    enum Page { Main, More, Display, Cal, Probe, Status, Options,
                Printer, Gpib, Clock, Date, Time, Errors };
    Page page = Main;
    std::string active, heading, notice;
    Menu::Strings lines;
    int cursor = -1, linkStart = -1, status = 0, usb = 0, address = 1;
    std::time_t clockOffset = 0;
    const char* menuText(const char* en,const char* zh) const { return chinese()?zh:en; }
    void show(Menu& m,Page next) {
        page = next;
        notice.clear();
        m.choices.clear();
        m.selected = -1;
        m.key = -1;
    }
    void back(Menu& m,Page parent) {
        if (m.button(4,menuText("Back","返回"))) show(m,parent);
    }
    void more(Menu& m,Page next,bool second) {
        if (m.button(4,menuText("- more -","更多"),second?"2 / 2":"1 / 2")) show(m,next);
    }
    static std::string pad(int n) {
        return (n<10?"0":"")+std::to_string(n);
    }
    static Menu::Strings range(int first,int last) {
        Menu::Strings items;
        for (int i=first;i<=last;++i) items.push_back(std::to_string(i));
        return items;
    }
    // A private simulated RTC. Setting it must not change the host clock.
    void clockMenu(Menu& m) {
        auto now = std::time(nullptr);
        auto local = now+clockOffset;
        auto tm = std::localtime(&local);
        if (!tm) { show(m,Options); return; }
        auto t = *tm;
        int year = t.tm_year+1900, month = t.tm_mon+1, day = t.tm_mday;
        auto days = [&] {
            const int last[] = {31,28,31,30,31,30,31,31,30,31,30,31};
            return last[month-1]+int(month==2 && year%4==0 && (year%100!=0 || year%400==0));
        };
        auto field = [&](int key,const char* label,int& v,int lo,int hi) {
            int chosen = m.pick(key,label,range(lo,hi),v-lo);
            if (chosen>=0) v = chosen+lo;
            return chosen>=0;
        };
        const std::string date = std::to_string(year)+"-"+pad(month)+"-"+pad(day);
        const std::string time = pad(t.tm_hour)+":"+pad(t.tm_min);
        bool changed = false;
        if (page==Clock) {
            m.title = menuText("Date/Time","日期时间");
            if (m.button(0,menuText("Date","日期"),date)) show(m,Date);
            if (m.button(1,menuText("Time","时间"),time)) show(m,Time);
            back(m,Options);
        } else if (page==Date) {
            m.title = menuText("Date","日期");
            changed |= field(0,menuText("Day","日"),day,1,days());
            changed |= field(1,menuText("Month","月"),month,1,12);
            changed |= field(2,menuText("Year","年"),year,2013,2045);
            back(m,Clock);
        } else {
            m.title = menuText("Time","时间");
            changed |= field(0,menuText("Hour","时"),t.tm_hour,0,23);
            changed |= field(1,menuText("Minute","分"),t.tm_min,0,59);
            back(m,Clock);
        }
        if (changed) {
            t.tm_year = year-1900;
            t.tm_mon = month-1;
            t.tm_mday = std::min(day,days());
            t.tm_isdst = -1;
            auto chosen = std::mktime(&t);
            if (chosen!=std::time_t(-1)) clockOffset = chosen-now;
            else notice = menuText("Date unavailable","无法设置该日期");
        }
        heading = menuText("Set Date and Time","设置日期和时间");
        lines = {date,time+":"+pad(t.tm_sec),menuText("Simulated clock","仿真时钟")};
    }
    void systemStatus(Menu& m,const Props& props) {
        const char* titles[] = {menuText("Horizontal","水平"),menuText("Vertical","垂直"),menuText("Trigger","触发"),menuText("Misc","其他")};
        m.title = menuText("Status","系统状态");
        for (int i=0;i<4;i++) if (m.button(i,titles[i])) status = i;
        back(m,More);
        heading = titles[status];
        auto value = [&](std::string key) {
            auto it = props.find(key);
            return it==props.end() ? std::string("--") : localized(it->second);
        };
        if (status==0) {
            lines = {menuText("Scale    ","时基    ")+value("timeDiv")+"/div",
                     menuText("Position    ","位置    ")+value("delay"),
                     menuText("Acquire    ","采集    ")+value("acquire"),
                     menuText("Averages    ","平均次数    ")+value("averages")};
        } else if (status==1) {
            for (auto n : {std::string("1"),std::string("2")}) {
                lines.push_back("CH"+n+"   "+value("display"+n)+"   "+value("scale"+n)+"/div   "+value("couple"+n));
                lines.push_back(menuText("Position    ","位置    ")+value("pos"+n)+" div   "+value("fine"+n));
                lines.push_back("BW   "+value("bw"+n)+menuText("    Invert   ","    反相   ")+value("invert"+n));
            }
        } else if (status==2) {
            lines = {menuText("Type    ","类型    ")+value("triggerType"),
                     menuText("Mode    ","模式    ")+value("triggerMode"),
                     menuText("Source    ","信号源    ")+value("trigger"),
                     menuText("Slope    ","斜率    ")+value("slope"),
                     menuText("Level    ","电平    ")+value("level")};
            if (value("triggerType")==menuText("Pulse","脉冲")) lines.push_back(value("pulseWhen")+" "+value("pulseWidth"));
        } else {
            lines = {"Tektronix   TBS1052B",menuText("Simulation / V4.06 reference","仿真 / 参考固件 V4.06"),
                     menuText("Serial number    --","序列号    --"),menuText("Rear USB    ","后置 USB    ")+usbModes()[usb],
                     menuText("GPIB address    ","GPIB 地址    ")+std::to_string(address),
                     menuText("No physical adapters","未连接实际适配器")};
        }
    }
    Menu::Strings usbModes() const {
        return {menuText("Auto Detect","自动检测"),menuText("Printer","打印机"),menuText("Computer","计算机")};
    }
    void settings(Menu& m,const Props& props) {
        m.title = menuText("Utility","辅助功能");
        switch (page) {
        case Main: {
            if (m.button(0,menuText("Display","显示"))) show(m,Display);
            Menu::Strings langs{"English","Français","Deutsch","Italiano","Español","Português","Русский",
                                "简体中文","繁體中文","한국어","日本語"};
            int i = int(std::find(langs.begin(),langs.end(),language)-langs.begin());
            if (m.choose(1,menuText("Language","语言"),langs,i)) {
                if (i==0 || i==7) language = langs[i];
                else notice = menuText("Simulation supports English and Simplified Chinese","仿真仅支持英文和简体中文");
            }
            if (m.button(2,menuText("Do Self Cal","执行自校准"))) show(m,Cal);
            if (m.button(3,menuText("Probe Check","探头检查"))) show(m,Probe);
            more(m,More,false);
            break;
        }
        case More:
            if (m.button(0,menuText("File Utilities","文件功能"))) m.open("File Utilities");
            if (m.button(1,menuText("Options","选项"))) show(m,Options);
            if (m.button(2,menuText("System Status","系统状态"))) { status = 0; show(m,Status); }
            more(m,Main,true);
            break;
        case Display: {
            m.title = menuText("Display","显示");
            int type = int(dots), mode = int(xy);
            const int duration[] = {0,1,2,5,-1};
            int persist = int(std::find(duration,duration+5,persistence)-duration);
            if (m.choose(0,menuText("Type","类型"),{menuText("Vectors","矢量"),menuText("Dots","点")},type)) dots = type!=0;
            if (m.choose(1,menuText("Persist","余辉"),{menuText("Off","关"),"1 s","2 s","5 s",menuText("Infinite","无限")},persist))
                persistence = duration[persist];
            if (m.choose(2,menuText("Format","格式"),{"YT","XY"},mode)) xy = mode!=0;
            backlight = std::clamp(backlight+m.adjust(3,menuText("Backlight","亮度"),std::to_string(backlight)+"%"),1,100);
            back(m,Main);
            break;
        }
        case Cal:
            heading = menuText("Self Calibration","自校正");
            lines = {menuText("No physical oscilloscope connected.","未连接实体示波器。"),
                     menuText("This simulation cannot calibrate hardware.","仿真无法执行硬件校正。")};
            if (m.button(0,menuText("OK","确定"))) notice = menuText("Calibration unavailable","无法执行校正");
            if (m.button(4,menuText("Cancel","取消"))) show(m,Main);
            break;
        case Probe:
            heading = menuText("Voltage Probe Check","电压探头检查");
            lines = {menuText("PROBE COMP is not a simulated source.","未模拟 PROBE COMP 校准信号。"),
                     menuText("Probe compensation cannot be verified.","无法验证探头补偿状态。")};
            if (m.button(0,menuText("More Info","更多信息"))) m.open("Help");
            if (m.button(4,menuText("Done","完成"))) show(m,Main);
            break;
        case Status: systemStatus(m,props); break;
        case Options:
            m.title = menuText("Options","选项");
            m.choose(0,menuText("Rear USB Port","后置 USB 端口"),usbModes(),usb);
            if (m.button(1,menuText("Printer Setup","打印机设置"))) show(m,Printer);
            if (m.button(2,menuText("GPIB Setup","GPIB 设置"))) show(m,Gpib);
            if (m.button(3,menuText("Date/Time","日期时间"))) show(m,Clock);
            if (m.button(4,menuText("Error Log","错误日志"))) show(m,Errors);
            break;
        case Printer:
            m.title = menuText("Printer Setup","打印机设置");
            m.choose(0,menuText("Print Button","打印键"),{menuText("Prints","打印"),menuText("Saves All","保存全部"),menuText("Saves Image","保存图像")},printAction);
            if (m.button(1,menuText("Ink Saver","省墨"),inkSaver?menuText("On","开"):menuText("Off","关"))) inkSaver = !inkSaver;
            m.choose(2,menuText("Layout","布局"),{menuText("Portrait","纵向"),menuText("Landscape","横向")},layout);
            m.choose(3,menuText("File Format","文件格式"),{"Bmp","Jpg"},imageFormat);
            back(m,Options);
            if (printAction==0) m.prompt = menuText("No printer connected","未连接打印机");
            break;
        case Gpib: {
            m.title = menuText("GPIB Setup","GPIB 设置");
            int v = m.pick(0,menuText("Address","地址"),range(1,30),address-1);
            if (v>=0) address = 1+v;
            m.prompt = menuText("No TEK-USB-488 adapter","未连接 TEK-USB-488 适配器");
            back(m,Options);
            break;
        }
        case Clock: case Date: case Time: clockMenu(m); break;
        case Errors: {
            heading = m.title = menuText("Error Log","错误日志");
            lines = {menuText("No hardware log available.","没有硬件日志。"),menuText("Power Cycle    --","电源周期    --")};
            const char* labels[] = {menuText("Page Up","上一页"),menuText("Page Down","下一页"),
                                    menuText("First Page","首页"),menuText("Last Page","末页")};
            for (int i=0;i<4;++i)
                if (m.button(i,labels[i])) notice = menuText("No hardware log available","没有硬件日志");
            back(m,Options);
            break;
        }
        }
    }

    // Short, original guides for the simulated controls. Use the menu that
    // was visible when Help was pressed to choose the initial topic.
    struct Topic {
        const char *page, *title, *chineseTitle, *text, *chineseText;
        int next;
    };
    inline static constexpr Topic topics[] = {
        {"Acquire","Acquisition","采集","Sample records one value per interval.\nPeak Detect keeps both extremes.\nAverage combines triggered records.",
         "采样模式每个间隔记录一个点。\n峰值检测保留间隔内的极值。\n平均模式组合多次触发的记录。",12},
        {"Measure","Automatic Measurements","自动测量","Choose a source, then turn and press\nthe knob to select a measurement.\nRead up to six results below the trace.\nUse gating to measure between cursors.",
         "选择信号源后转动并按下旋钮选择测量项。\n波形下方最多显示六项测量结果。\n启用门控后只测量两条游标之间的数据。",3},
        {"Autoset","Autoset and Autorange","自动设置与自动量程","Press Autoset to find a suitable scale.\nHold it for over 1.5 seconds to toggle\nautomatic range tracking.",
         "按自动设置可自动选择量程。\n按住超过 1.5 秒可开关自动量程跟踪。",14},
        {"Cursor","Cursors","游标","Select Time or Amplitude, then source.\nChoose cursor 1 or 2 and turn the knob.\nTime is relative to the trigger point.",
         "选择时间或幅度，然后选择信号源。\n选中游标 1 或 2 后转动旋钮。\n时间读数相对于触发时刻。",1},
        {"Display","Display","显示","Utility opens Display. Select dots or\nvectors and set the persistence time.\nXY plots CH1 on X and CH2 on Y.",
         "按辅助功能选择显示。设置点或矢量模式，\n再选择余辉时间。XY 模式以 CH1 为横轴，\n以 CH2 为纵轴。",13},
        {"FFT","FFT Spectrum","FFT 频谱","Select a source and window. Zoom to\ninspect nearby frequency components.\n0 dBV corresponds to 1 V RMS.",
         "选择信号源和窗函数，放大频谱以观察\n相邻频率分量。0 dBV 对应 1 V 有效值。",0},
        {"Function","Function","功能","Select a function from the side menu.\nUse TrendPlot to track readings over\ntime or Counter to inspect frequency.",
         "从侧菜单选择功能。使用趋势图观察读数\n随时间的变化，或使用计数器查看频率。",1},
        {"Help","Help on Help","帮助系统","Press Help while a menu is visible.\nTurn the knob to highlight a link.\nPress Show Topic or push the knob.\nIndex lists topics. Back retraces links.",
         "在菜单中按帮助键打开相关主题。\n转动旋钮选中链接，按显示主题或按下旋钮。\n选择索引查看主题，选择返回回到上一主题。",13},
        {"Math","Math Waveforms","数学波形","Choose addition, subtraction or product.\nCheck the source order for subtraction.\nAdjust math position and scale.",
         "选择加、减或乘法，减法需核对信号源顺序。\n可调整数学波形的位置和量程。",1},
        {"Probe","Probe Check","探头检查","Real probes need a compensation source.\nThe simulator cannot verify the physical\nprobe or perform a hardware calibration.",
         "实体探头检查需要补偿信号。\n仿真无法验证实体探头或执行硬件校准。",14},
        {"Ref","Reference Waveforms","参考波形","Use Save/Recall to store a waveform.\nPress Ref to show or hide each reference.\nReferences are displayed in white.",
         "在保存和调取菜单中存储波形。\n按 Ref 显示或隐藏参考波形。\n参考波形用白色显示。",11},
        {"Save/Recall","Save and Recall","保存和调取","Select a setup or waveform slot.\nUse Recall to retrieve stored data.\nUse File Utilities to manage folders.",
         "选择设置或波形的存储位置。\n选择调取可读取已保存的数据。\n在文件功能中管理文件夹。",10},
        {"Trigger","Triggering","触发","Choose the source and edge. Adjust Level\nor push the knob to set the midpoint.\nNormal waits for a qualifying event.",
         "选择信号源和边沿，调整触发电平，\n或按下电平旋钮设为中点。\n正常模式会等待符合条件的事件。",0},
        {"Utility","Utility Menu","辅助功能","Choose Display to change the graticule\nformat. Use the next menu page to see\nSystem Status and interface options.",
         "选择显示可设置显示格式。\n切换到下一页可查看系统状态与接口选项。",4},
        {"CH1","Vertical Controls","垂直控制","The channel key opens its menu. Set\ncoupling and bandwidth there. Scale\nsets volts per division. Position moves\nthe zero reference.",
         "按通道键进入菜单，选择耦合方式和带宽。\n量程旋钮调节每格电压，位置旋钮移动\n零电平参考位置。",9},
        {"Zoom","Zoom","缩放","Use Zoom to examine part of a record.\nAdjust scale and position to select\nthe portion to inspect.",
         "使用缩放查看记录的一部分，\n调整量程和位置以确定观察范围。",3}
    };
    static constexpr int topicCount = sizeof(topics)/sizeof(Topic);
    static constexpr int perPage = 8;
    int topic = 7, indexPos = 0, link = 0;
    std::vector<int> history;
    std::string returnTo;
    std::string title(int i) const { return menuText(topics[i].title,topics[i].chineseTitle); }
    void help(Menu& m) {
        if (active!="Help") {
            returnTo = m.last=="Help" ? "" : m.last;
            std::string from = returnTo;
            if (from=="Snapshot" || from=="Snapshot Data") from = "Measure";
            if (from=="Probe 1" || from=="Probe 2") from = "Probe";
            if (from=="File Utilities") from = "Save/Recall";
            if (from=="Counter" || from=="TrendPlot" || from=="Limit Test" || from=="Data Logging")
                from = "Function";
            if (from=="CH2") from = "CH1";
            if (from=="Autorange") from = "Autoset";
            if (from=="Utility" && page==Probe) from = "Probe";
            if (from=="Utility" && page==Display) from = "Display";
            topic = 7;
            for (int i=0;i<topicCount;++i) if (from==topics[i].page) topic = i;
            history.clear();
            link = indexPos = 0;
        }
        m.title = menuText("Help","帮助");
        bool follow = m.button(0,menuText("Show Topic","显示主题")) || m.push;
        auto visit = [&](int next) {
            if (history.size()==64) history.erase(history.begin());
            history.push_back(topic);
            topic = next;
            link = 0;
        };
        if (m.button(4,menuText("Exit","退出"))) { m.open(returnTo); return; }
        if (topic<0) {
            int delta = m.ticks;
            if (m.button(1,menuText("Page Up","上一页"))) delta = -perPage;
            if (m.button(2,menuText("Page Down","下一页"))) delta = perPage;
            indexPos = std::clamp(indexPos+delta,0,topicCount-1);
            if (follow) visit(indexPos);
        } else {
            link = std::clamp(link+m.ticks,0,1);
            if (follow) visit(link ? 7 : topics[topic].next);
            if (m.button(1,menuText("Index","索引"))) visit(-1);
            if (m.button(2,menuText("Help on Help","帮助系统"))) visit(7);
        }
        if (m.button(3,menuText("Back","返回")) && !history.empty()) {
            topic = history.back();
            history.pop_back();
            link = 0;
        }
        if (topic<0) {
            heading = menuText("Index","索引");
            int start = (indexPos/perPage)*perPage;
            for (int i=start;i<std::min(topicCount,start+perPage);i++) lines.push_back(title(i));
            cursor = indexPos-start;
            linkStart = 0;
        } else {
            heading = title(topic);
            std::string body = menuText(topics[topic].text,topics[topic].chineseText);
            for (size_t start=0;start<body.size();) {
                size_t end = body.find('\n',start);
                lines.push_back(body.substr(start,end-start));
                if (end==std::string::npos) break;
                start = end+1;
            }
            lines.push_back("");
            linkStart = int(lines.size());
            lines.push_back("<"+title(topics[topic].next)+">");
            lines.push_back("<"+title(7)+">");
            cursor = linkStart+link;
        }
    }

public:
    void update(Menu& m,const Props& props) {
        heading.clear();
        lines.clear();
        linkStart = cursor = -1;
        if (active!=m.page || m.ticks || m.key>=0 || m.push) notice.clear();
        const auto entry = m.page;
        if (entry=="Utility") settings(m,props);
        if (entry=="Help") help(m);
        active = entry;
        if (!notice.empty()) m.prompt = notice;
    }

    bool draw(Gfx& g,Rect grid) const {
        if (heading.empty() || grid.w<=0 || grid.h<=0) return false;
        // Data sheet 3GW-30004-6, Help screenshot: dark heading and
        // footer, light blue body, underlined links and a vertical track.
        const float u = grid.w/675.f, h = grid.h/443.f;
        const auto navy = rgba(17,33,121), blue = rgba(105,179,252), white = rgba(255,255,255);
        g.pushClip(grid);
        g.fillRect(grid,navy);
        g.fillRect({grid.x,grid.y+49*h,grid.w,354*h},blue);
        g.strokeRect(grid,std::max(1.f,u),rgba(255,148,0));
        const float px = std::min(21*u,27*h), left = grid.x+10*u;
        g.text({left,grid.y+24*h},heading,px,white);
        for (int i=0;i<int(lines.size());++i) {
            const float y = grid.y+(74+i*42)*h;
            const bool linked = linkStart>=0 && i>=linkStart;
            const auto col = i==cursor ? white : linked ? rgba(5,21,170) : rgba(0,0,0);
            if (i==cursor) g.fillRect({left-2*u,y-17*h,635*u,34*h},navy);
            auto shown = g.ellipsize(lines[i],px,628*u);
            g.text({left,y},shown,px,col);
            if (linked) g.line({left,y+14*h},{left+g.textWidth(shown,px),y+14*h},std::max(1.f,u),col);
        }
        if (active=="Help") {
            const float thumb = topic<0 ? 354.f*perPage/topicCount : 354.f;
            g.fillRect({grid.r()-17*u,grid.y+49*h,16*u,354*h},white);
            g.fillRect({grid.r()-15*u,grid.y+(51+(topic<0 ? indexPos/perPage : 0)*thumb)*h,12*u,(thumb-4)*h},rgba(124,176,255));
        }
        g.popClip();
        return true;
    }
};
} // namespace tek
