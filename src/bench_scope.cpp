#include "app.h"
#include "i18n.h"
#include <cstdio>

// The acquisition state belongs to Simulator. Closing this panel must not
// restart a stopped or armed scope, or pause other instruments on the bench.
#include "bench.h"
#include "scope_plot.h"
#include "scope_analysis.h"
#include "scope_spectrum.h"
#include "scope_measurements.h"
#include "tek_face.h"
#include "tek_menu.h"
#include "tek_functions.h"
#include "tek_utility.h"
#include <deque>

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

using Strings = tek::Menu::Strings;
using Samples = std::vector<float>;
using Pair = std::array<Samples,2>;
using Mode = Simulator::Acquisition;
using Color = uint32_t;
constexpr Color yellow = rgba(255,244,0), cyan = rgba(0,255,255), red = rgba(255,60,59),
                white = rgba(246,245,246), orange = rgba(255,173,0);
constexpr Color traceColors[] = {yellow,cyan,red,orange,white,white};
struct Reference {
    Samples x,y;
    double scale = 1, shift = 0, span = 0, delay = 0;
    bool visible = false;
};
struct DisplayRecord {
    double stamp;
    Samples x;
    Pair y;
};

struct TekScope {
    App& app;
    const int pid;
    tek::Menu menu;
    tek::Utility utility;
    tek::Functions functions;
    Props props, undo;
    std::array<Props,10> setups;
    std::array<Reference,2> refs;
    std::deque<DisplayRecord> history;
    using Measurement = std::pair<int,int>;
    std::vector<Measurement> selected;
    std::array<bench::Measurements,3> results{};
    int snapshot = 0, measurementSource = 0, saveAction = 0, slot = 0, destination = 0;
    int saveSource = 0, reference = 0;
    int autorange = 0, triggerPage = 0;
    int cursorType = 0, source = 0, cursor = -1, fftCh = 0, window = 0, zoom = 0;
    int op = 0, order = 0, gateCursor = 0;
    int probeType[2]{}, attenuation[2]{}, current[2]{2,2};
    bool gating = false, fftOn = false, mathOn = false, overlay = false;
    bool autoset = false, triggerView = false, magnify = false;
    double mathScale = 1, mathPos = 0, pan = 0, zoomFactor = 2, zoomCenter = .5;
    std::array<double,2> times{.25,.75}, levels{.25,.75};
    double span = 0, delay = 0;
    std::array<bench::Rotor,8> rotors{};
    int drag = -1;
    bench::DialDrag gesture;
    Uint64 nextRange = 0, messageUntil = 0;
    std::string message;
    bool stopped = false, scan = false, peak = false;
    std::array<SimResult::ScopeReading,2> readings{};
    std::array<double,2> noise{};
    Samples xs, math;
    Pair channels;
    bench::Spectrum fft;
    int trig = 0;
    const Strings windows{"Hanning","Flattop","Rectangular"};
    const Strings sources{"Ch1","Ch2","Math","FFT","Ref A","Ref B"};
    explicit TekScope(App& a,int id) : app(a),pid(id) {}
    void note(std::string msg) { message = std::move(msg); messageUntil = SDL_GetTicks()+2400; }
    void set(const std::string& key,const std::string& value) {
        props[key] = value;
        app.setPartProp(pid,key,value);
    }
    void run(Mode mode) {
        if (!app.simOn) app.toggleSim();
        app.activeSimulator().acquire(pid,mode);
    }
    bool visible(int k) const {
        return k==2 ? mathOn : props.at(k?"display2":"display1")!="Off";
    }
    double factor(int ch) const {
        constexpr double v[] = {1,10,20,50,100,500,1000}, a[] = {.2,1,2,5,10,50,100,1000};
        return ch>1?1:probeType[ch]?a[current[ch]]:v[attenuation[ch]];
    }
    const char* unit(int ch) const { return ch<2 && probeType[ch]?"A":ch==2 && op==1?"VV":"V"; }
    double scale(int k) const { return k<2?bench::voltsDiv(props,k):k==2?mathScale:refs[k-4].scale; }
    double position(int k) const { return k<2?bench::position(props,k):k==2?mathPos:refs[k-4].shift; }
    const Samples& signal(int k) const { return k<2?channels[k]:k==2?math:k==3?fft.db:refs[k-4].y; }
    void choice(int i,const std::string& title,const std::string& property,const Strings& options) {
        auto it = std::find(options.begin(),options.end(),props[property]);
        int v = it==options.end()?0:int(it-options.begin());
        if (menu.choose(i,title,options,v)) set(property,options[v]);
    }
    void channel(int k) {
        auto key = k?"display2":"display1";
        auto name = k?"CH2":"CH1";
        if (!visible(k)) set(key,"On");
        else if (menu.page==name) { set(key,"Off"); menu.open(""); return; }
        menu.open(name);
    }
    void autoRange() {
        if (!(autoset || (autorange && !stopped && SDL_GetTicks()>=nextRange)) || xs.empty()) return;
        nextRange = SDL_GetTicks()+600;
        autoset = false;
        Props next{{"triggerType","Edge"},{"slope","Rising"},{"triggerMode","Auto"},{"triggerCoupling","DC"},
                   {"holdoff","0s"},{"trigger","CH1"}};
        double lowest = 0;
        if (autorange!=2) next["delay"]="0s";
        for (int k=0;k<2;++k) {
            if (channels[k].empty()) continue;
            auto& r = readings[k];
            if (autorange!=3) {
                double v = std::max(std::fabs(r.high),std::fabs(r.low));
                if (v>0) next[k?"scale2":"scale1"] = formatSI(scopeStep(v/3.6,1,.002,5),"V");
                next[k?"couple2":"couple1"]="DC";
                next[k?"pos2":"pos1"]="0";
                next[k?"display2":"display1"]="On";
            }
            if (r.hz>0 && (!lowest || r.hz<lowest)) {
                lowest = r.hz;
                next["trigger"]=k?"CH2":"CH1";
                next["level"]=formatSI((r.low+r.high)/2,"V");
                if (autorange!=2) next["timeDiv"]=formatSI(scopeStep(.2/r.hz,1,5e-9,50),"s");
            }
        }
        app.setPartProps(pid,next);
    }
    void recallDefaults() {
        auto defaults = mergedProps("tbs1052b",{});
        defaults["timeDiv"]="500us";
        defaults["acquire"]="Sample";
        defaults["display2"]="Off";
        app.setPartProps(pid,defaults);
        utility.defaultDisplay();
        selected.clear();
        history.clear();
        for (auto& r:refs) r.visible=false;
        mathOn=fftOn=magnify=autoset=gating=false;
        autorange=cursorType=0;
        times = levels = {.25,.75};
        menu.open("");
        run(Mode::Run);
        note("Default setup recalled");
    }
    // Knob index follows vertical positions, scales, horizontal pair, trigger,
    // and the multipurpose push encoder. Drag or scroll over the physical knob.
    struct Rotation { int ticks; bool press; };
    Rotation dial(tek::Face& f,int id,float x,float y,float r,const std::string& hint) {
        auto hit = f.rect(x-r-1,y-r-1,2*r+2,2*r+2);
        auto& in = f.in;
        bool hot = f.ui.hotRect(hit);
        if (hot) f.ui.tooltip(hit,hint);
        if (hot && in.pressed) { drag=id; gesture.begin(in.pressPos-hit.center(),r*f.s*.65f); }
        int ticks=0;
        bool press=false;
        if (drag==id) {
            ticks=gesture.delta(in,hit,std::max(3.f,f.s*3),28);
            if (!in.down) {
                press=in.released && !gesture.moved && hot;
                drag=-1;
            }
        } else if (hot) ticks=f.ui.wheelSteps("tek.dial."+std::to_string(id),hit);
        double angle=rotors[id].turn(ticks*bench::revolution/28,drag!=id && !f.ui.reduceMotion);
        f.knob(x,y,r,angle,hot || drag==id,drag==id && !gesture.moved);
        return {ticks,press};
    }
    void toggleZoom() {
        magnify=!magnify;
        menu.open(magnify?"Zoom":"");
    }
    void turnScale(int id,Rotation d) {
        // Simulator shortcuts share the channel menu and magnifier state.
        if (d.press) {
            if (id==2) toggleZoom();
            else {
                const auto key=id?"fine2":"fine1";
                set(key,props[key]=="Fine"?"Coarse":"Fine");
                note(std::string(id?"CH2":"CH1")+" Volts/Div "+props[key]);
            }
            return;
        }
        if (!d.ticks) return;
        autorange=0;
        double v = id==2?span/10:scale(id), lo=id==2?5e-9:.002, hi=id==2?50:5;
        if (id<2 && props[id?"fine2":"fine1"]=="Fine")
            v = std::clamp(v*std::pow(10.,-d.ticks/100.),lo,hi);
        else for (int i=0;i<std::abs(d.ticks);++i) v=scopeStep(v,d.ticks>0?-1:1,lo,hi);
        set(id==2?"timeDiv":id?"scale2":"scale1",formatSI(v,id==2?"s":"V"));
    }
    void controls(tek::Face& f) {
        using F = tek::Face;
        f.body();
        auto press = [&](float x,float y,const std::string& name,Color c=F::plastic,const std::string& second="") {
            return f.button(x,y,29,13,name,c,second,second.empty()?5.9:5.5);
        };
        if (press(501,154,"Cursor")) menu.open("Cursor");
        if (press(543,154,"Measure")) menu.open("Measure");
        if (press(585,154,"Help")) menu.open("Help");
        if (press(627,154,"Run / Stop",stopped?rgba(255,126,102):F::lime))
            run(stopped?Mode::Run:Mode::Stop);
        if (press(501,178,"",magnify?F::lime:F::plastic)) toggleZoom();
        f.disc(500,177,2.5,F::ink); f.disc(500,177,1.8,F::plastic);
        f.mark(502,179,505,181,1,F::ink);
        if (press(543,178,"Save",F::plastic,"Recall")) menu.open("Save/Recall");
        if (press(585,178,"Default",F::plastic,"Setup")) recallDefaults();
        if (press(627,178,"Single",app.activeSimulator().acquisition(pid)==Mode::Single?F::lime:F::plastic)) {
            autorange=0; run(Mode::Single);
        }
        if (press(543,202,"Function",F::dark)) menu.open("Function");
        if (press(585,202,"Utility")) { utility.home(); menu.open("Utility"); }
        if (press(627,202,"Autoset",F::dark)) {
            undo=props;
            bool held=SDL_GetTicks()-f.in.pressTime>1500;
            autorange=held && !autorange?1:0;
            menu.open(held?"Autorange":"Autoset");
            if (props["triggerMode"]=="Normal") set("triggerMode","Auto");
            if (stopped) run(Mode::Run);
            autoset=true;
        }
        autoRange();
        if (f.button(434,245,18,12,"M",rgba(253,167,168))) {
            mathOn = !mathOn || menu.page!="Math";
            fftOn=false;
            menu.open(mathOn?"Math":"");
        }
        if (f.button(434,275,18,12,"FFT",rgba(255,178,100))) {
            fftOn = !fftOn || menu.page!="FFT";
            mathOn=false;
            menu.open(fftOn?"FFT":"");
        }
        if (f.button(434,310,18,12,"R")) menu.open("Ref");
        for (int k=0;k<2;++k) {
            float x=k?526:468;
            if (f.button(x,275,22,13,k?"2":"1",visible(k)?(k?F::cyan:F::yellow):F::plastic,"",8)) channel(k);
            auto pos=dial(f,k,x,245,11,"Position / Push to Set Zero");
            if (pos.ticks || pos.press)
                set(k?"pos2":"pos1",num(pos.press?0:std::clamp(position(k)+.1*pos.ticks,-4.,4.),2));
            turnScale(k,dial(f,k+2,x,310,16,"Volts/div / Push for Coarse or Fine"));
        }
        auto h=dial(f,4,585,245,11,"Position / Push to Set Zero");
        if ((h.ticks || h.press) && !scan)
            set("delay",formatSI(h.press?0:std::clamp(delay+h.ticks*span/100,-span/2,span/2),"s"));
        if (press(585,275,"Acquire")) menu.open("Acquire");
        turnScale(2,dial(f,5,585,310,16,"Sec/div / Push to Toggle Zoom"));
        Rect hit=f.rect(612,237,30,16);
        triggerView=f.in.down && hit.contains(f.in.pressPos) && SDL_GetTicks()-f.in.pressTime>1500;
        if (press(627,245,"Menu") && SDL_GetTicks()-f.in.pressTime<=1500) {
            triggerPage=0;
            menu.open("Trigger");
        }
        auto lev=dial(f,6,627,275,11,"Level / Push to Set 50%");
        if (lev.press && !stopped && !scan && !channels[trig].empty())
            set("level",formatSI((readings[trig].low+readings[trig].high)*.5,"V"));
        if (lev.ticks) set("level",num(std::clamp(bench::setting(props,"level",0,-300,300)+lev.ticks*.1*scale(trig),-300.,300.),6)+"V");
        if (press(627,310,"Force Trig") && !stopped && !scan) app.activeSimulator().forceTrigger(pid);
        auto& usb=functions.usb;
        Rect port=f.rect(389,367,24,10);
        if (f.ui.hotRect(port) && f.in.released && port.contains(f.in.pressPos)) note(usb.toggle());
        f.ui.tooltip(port,usb.mounted?"Remove virtual USB drive":"Connect virtual USB drive");
        if (usb.mounted) f.slab(390,369,22,6,1,F::lime);
        if (f.button(404,166,15,15,"")) {
            if (utility.printAction) usb.save(utility.printAction-1,saveSource,utility.imageFormat,*this);
            else note("Printer not connected");
        }
        f.slab(400,161,8,10,.5,F::dark); f.slab(401,162,5,3,0,F::pale); f.slab(402,167,4,3,0,F::pale);
        int soft=-1;
        for (int i=0;i<5;++i) if (f.button(403,194+29*i,19,13,"",F::plastic,"",6,2)) soft=i;
        if (f.button(403,337,16,16,"")) {
            if (!menu.choices.empty()) menu.choices.clear();
            else menu.open(menu.page.empty()?menu.last:"");
        }
        f.ui.tooltip(f.rect(394,328,19,19),"Menu On/Off");
        auto encoder=dial(f,7,453,178,21,"Multipurpose / Press to Select");
        f.disc(418,178,2.3,menu.selected>=0?F::lime:F::rim);
        menu.begin(soft,encoder.ticks,encoder.press);
    }
    void triggerMenu() {
        auto& m=menu;
        bool pulse=props["triggerType"]=="Pulse";
        if (!triggerPage) {
            int kind=m.pick(0,"Type",{"Edge","Video","Pulse"},pulse?2:0);
            if (kind==1) note("Video sync decoder unavailable");
            if (kind==0 || kind==2) set("triggerType",kind==0?"Edge":"Pulse");
            Strings inputs{"CH1","CH2","Ext","Ext/5"};
            if (!pulse) inputs.push_back("AC Line");
            int input=m.pick(1,"Source",inputs,trig);
            if (input>1) note("No external trigger or line input");
            else if (input>=0) set("trigger",inputs[input]);
            if (pulse) {
                choice(2,"When","pulseWhen",{"=","!=",">","<"});
                double width=bench::pulseWidth(props);
                int n=m.adjust(3,"Pulse Width",formatSI(width,"s"));
                if (n) set("pulseWidth",formatSI(std::clamp(width*std::pow(10.,n/80.),33e-9,10.),"s"));
            } else {
                choice(2,"Slope","slope",{"Rising","Falling"});
                choice(3,"Mode","triggerMode",{"Auto","Normal"});
            }
        } else {
            if (pulse) {
                int val=m.pick(0,"Polarity",{"Positive","Negative"},props["slope"]=="Falling");
                if (val>=0) set("slope",val?"Falling":"Rising");
                choice(1,"Mode","triggerMode",{"Auto","Normal"});
            }
            choice(pulse?2:0,"Coupling","triggerCoupling",{"DC","AC","Noise Reject","HF Reject","LF Reject"});
            double hold=bench::setting(props,"holdoff",0,0,10);
            int n=m.adjust(pulse?3:1,"Holdoff",hold?formatSI(hold,"s"):"Minimum");
            if (n) set("holdoff",formatSI(std::clamp(hold+n*span/100,0.,10.),"s"));
        }
        if (m.button(4,"- more -",triggerPage?"page 2 of 2":"page 1 of 2")) triggerPage^=1;
    }
    void vertical(int k) {
        auto& m=menu;
        auto n=std::to_string(k+1);
        if (m.page=="Probe "+n) {
            m.title="Probe";
            m.choose(0,"Probe",{"Voltage","Current"},probeType[k]);
            if (probeType[k]) m.choose(1,"Scale",{"5 V/A","1 V/A","500 mV/A","200 mV/A","100 mV/A","20 mV/A","10 mV/A","1 mV/A"},current[k]);
            else m.choose(1,"Attenuation",{"1X","10X","20X","50X","100X","500X","1000X"},attenuation[k]);
            if (m.button(4,"Back")) m.open("CH"+n);
            return;
        }
        choice(0,"Coupling","couple"+n,{"DC","AC","GND"});
        if (m.button(1,"BW Limit",props["bw"+n]=="20MHz"?"20 MHz":"Off")) set("bw"+n,props["bw"+n]=="20MHz"?"Full":"20MHz");
        choice(2,"Volts/Div","fine"+n,{"Coarse","Fine"});
        if (m.button(3,"Probe",probeType[k]?formatSI(1/factor(k),"V/A"):num(factor(k))+"X")) m.open("Probe "+n);
        if (m.button(4,"Invert",props["invert"+n])) set("invert"+n,props["invert"+n]=="On"?"Off":"On");
    }
    void saveRecall() {
        auto& m=menu;
        if (m.choose(0,"Action",{"Save All","Save Image","Save Setup","Save Waveform","Recall Setup","Recall Waveform"},saveAction))
            destination=0;
        bool recall=saveAction>=4;
        if (saveAction==2 || saveAction==4) {
            m.choose(1,recall?"Recall From":"Save To",{"Setup","File"},destination);
            if (!destination) {
                m.choose(2,"Setup",{"1","2","3","4","5","6","7","8","9","10"},slot);
                if (m.button(4,recall?"Recall":"Save")) {
                    if (!recall) { setups[slot]=props; note("Setup saved"); }
                    else if (setups[slot].empty()) note("Setup memory empty");
                    else { app.setPartProps(pid,setups[slot]); note("Setup recalled"); }
                }
                return;
            }
        } else if (saveAction==3) {
            m.choose(1,"Save To",{"Ref","File"},destination);
            if (!destination && saveSource>3) saveSource=0;
            m.choose(2,"Source",destination?sources:Strings{"Ch1","Ch2","Math","FFT"},saveSource);
            if (!destination) {
                m.choose(3,"To",{"Ref A","Ref B"},reference);
                if (m.button(4,"Save")) {
                    if (signal(saveSource).empty()) { note("No waveform"); return; }
                    auto& r=refs[reference];
                    r.y=signal(saveSource);
                    r.delay=saveSource==3?0:delay;
                    r.visible=true;
                    if (saveSource==3) {
                        r.x.resize(r.y.size());
                        for (size_t i=0;i<r.x.size();++i) r.x[i]=float(i)/(r.x.size()-1);
                        r.scale=10; r.shift=2; r.span=fft.rate/2;
                    } else {
                        r.x=xs; r.scale=scale(saveSource); r.shift=position(saveSource); r.span=span;
                    }
                    note("Waveform saved to "+sources[reference+4]);
                }
                return;
            }
        } else if (saveAction==0) {
            m.choose(1,"Print Button",{"Prints","Save All","Save Image"},utility.printAction);
        } else if (saveAction==1) {
            m.choose(1,"File Format",{"BMP","JPEG"},utility.imageFormat);
        } else m.choose(1,"To",{"Ref A","Ref B"},reference);
        functions.usb.saveRecall(m,saveAction,saveSource,reference,utility.imageFormat,*this);
    }
    void measureMenu() {
        auto& m=menu;
        if (m.page=="Snapshot") {
            m.choose(0,"Source",{"Ch1","Ch2","Math"},snapshot);
            if (m.button(1,"Run")) m.open("Snapshot Data");
            if (m.button(4,"Back")) m.open("Measure");
            return;
        }
        if (m.page=="Snapshot Data") {
            m.title="Snapshot";
            if (m.button(4,"Back")) m.open("Snapshot");
            return;
        }
        if (m.button(0,"Measure Gating",gating?"On":"Off")) gating=!gating;
        if (gating && m.selected==0) {
            if (m.push) gateCursor^=1;
            times[gateCursor]=std::clamp(times[gateCursor]+m.ticks/500.,0.,1.);
        }
        for (int k=0;k<3;++k) {
            Strings names;
            for (int id:bench::measurementOrder) names.push_back(bench::measurementName(id));
            int i=m.pick(k+1,sources[k],names,0);
            m.rows[k+1].value="";
            if (m.selected==k+1) { measurementSource=k; m.caption="Measurements"; }
            if (i<0) continue;
            m.choices=names;
            Measurement item{k,bench::measurementOrder[i]};
            auto it=std::find(selected.begin(),selected.end(),item);
            if (it!=selected.end()) selected.erase(it);
            else if (!visible(k) || signal(k).empty()) note(sources[k]+" off or no record");
            else if (selected.size()==6) note("Six measurements selected");
            else selected.push_back(item);
        }
        if (m.button(4,"Snapshot")) m.open("Snapshot");
        m.prompt="Use multipurpose knob to select measurement type.";
    }
    void analysisMenu() {
        auto& m=menu;
        if (m.page=="Math") {
            m.choose(0,"Operation",{"-","x","+"},op);
            if (op==0) m.choose(1,"Sources",{"Ch1-Ch2","Ch2-Ch1"},order);
            else m.rows[1]={"Sources",op==1?"Ch1 x Ch2":"Ch1 + Ch2"};
            mathPos=std::clamp(mathPos+.1*m.adjust(2,"Position",num(mathPos,1)+" div"),-4.,4.);
            int t=m.adjust(3,"Scale",formatSI(mathScale,unit(2))+"/div");
            if (t) mathScale=scopeStep(mathScale,t,.001,100);
        } else if (m.page=="FFT") {
            if (m.button(0,"Source Wfm",overlay?"On":"Off")) overlay=!overlay;
            m.choose(1,"Source",{"Ch1","Ch2"},fftCh);
            m.choose(2,"Window",windows,window);
            m.choose(3,"FFT Zoom",{"X1","X2","X5","X10"},zoom);
        } else if (m.page=="Cursor") {
            m.choose(0,"Type",{"Off","Amplitude","Time"},cursorType);
            m.choose(1,"Source",sources,source);
            if (!cursorType) return;
            auto& cursors=cursorType==2?times:levels;
            for (int i=0;i<2;++i) {
                int steps=m.adjust(3+i,"Cursor "+std::to_string(i+1),"");
                cursors[i]=std::clamp(cursors[i]+steps*(cursorType==2?.002:-.002),0.,1.);
            }
        } else if (m.page=="Acquire") {
            if (m.button(0,"Sample",!peak && props["acquire"]!="Average"?"✓":"")) set("acquire","Sample");
            if (m.button(1,"Peak Detect",peak?"✓":"")) set("acquire","Peak Detect");
            if (m.button(2,"Average",props["acquire"]=="Average"?"✓":"")) set("acquire","Average");
            if (props["acquire"]=="Average") choice(3,"Averages","averages",{"4","16","64","128"});
            if (props["acquire"]=="Peak Detect" && !peak) m.prompt="Sample mode at this time base";
        } else if (m.page=="Zoom") {
            zoomFactor=std::clamp(zoomFactor*std::pow(1.25,m.adjust(0,"Scale",formatSI(span/10/zoomFactor,"s"))),1.,100.);
            double margin=.5/zoomFactor;
            zoomCenter=std::clamp(zoomCenter+m.adjust(1,"Position",formatSI((zoomCenter-.5)*span,"s"))*.01/zoomFactor,margin,1-margin);
        } else if (m.page=="Ref") {
            for (int i=0;i<2;++i) {
                auto& ref=refs[i];
                if (m.button(i,sources[i+4],ref.y.empty()?"Empty":ref.visible?"On":"Off") && !ref.y.empty())
                    ref.visible=!ref.visible;
            }
        }
    }
    void autoMenu() {
        auto& m=menu;
        if (m.page=="Autorange") {
            if (m.button(0,"Autorange",autorange?"On":"Off")) autorange=autorange?0:1;
            if (m.button(1,"Vertical & Horizontal")) autorange=1;
            if (m.button(2,"Vertical")) autorange=2;
            if (m.button(3,"Horizontal")) autorange=3;
        } else {
            auto hz=readings[trig].hz;
            if (m.button(0,"Multi Cycle") && hz>0) set("timeDiv",formatSI(scopeStep(.2/hz,1,5e-9,50),"s"));
            if (m.button(1,"Single Cycle") && hz>0) set("timeDiv",formatSI(std::clamp(.125/hz,5e-9,50.),"s"));
            bool square = std::isfinite(results[trig][6]) && results[trig][6]*hz<.1;
            if (square) {
                if (m.button(2,"Rising Edge")) set("slope","Rising");
                if (m.button(3,"Falling Edge")) set("slope","Falling");
            } else if (m.button(2,"FFT")) { fftOn=true; fftCh=trig; m.open("FFT"); }
        }
        if (m.button(4,"Undo") && !undo.empty()) { app.setPartProps(pid,undo); autorange=0; m.open(""); }
    }
    std::string measurement(int k,int id) const {
        double v=results[k][id];
        if (!std::isfinite(v)) return "?";
        std::string u=bench::measurementUnit(id);
        if (u=="%" || u=="°") return num(v,2)+u;
        if (u.empty()) return num(v);
        if (u=="V") return formatSI(v*factor(k),unit(k));
        return formatSI(v,u.c_str());
    }
    void update() {
        const auto page=menu.page;
        if (page=="CH1" || page=="Probe 1") vertical(0);
        else if (page=="CH2" || page=="Probe 2") vertical(1);
        else if (page=="Measure" || page=="Snapshot" || page=="Snapshot Data") measureMenu();
        else if (page=="Trigger") triggerMenu();
        else if (page=="Save/Recall") saveRecall();
        else if (page=="Autoset" || page=="Autorange") autoMenu();
        else analysisMenu();
        utility.update(menu,props);
        const char* operation = op==1?"CH1*CH2":op==2?"CH1+CH2":order?"CH2-CH1":"CH1-CH2";
        math = mathOn && !peak ? bench::mathTrace(channels,operation) : Samples{};
        fft = fftOn ? bench::spectrum(xs,channels[fftCh],span,windows[window]) : bench::Spectrum{};
        functions.voltsDiv={scale(0),scale(1)};
        functions.position={position(0),position(1)};
        functions.visible={visible(0),visible(1),mathOn};
        functions.mathScale=mathScale;
        functions.mathPosition=mathPos;
        functions.delay=delay;
        functions.cursorA=times[0];
        functions.cursorB=times[1];
        functions.update(menu,app.sim,pid,span,math,!stopped);
        if (!selected.empty() || menu.page=="Snapshot Data" || menu.page=="Autoset") {
            for (int k=0;k<3;++k) {
                results[k].fill(bench::noReading);
                if (scan || utility.xy || !visible(k)) continue;
                if (k==2) results[k]=bench::measurements(xs,Pair{math,{}},0,span,times[0],times[1],gating);
                else results[k]=bench::measurements(xs,channels,k,span,times[0],times[1],gating,noise);
            }
        }
        if (!utility.persistence || utility.xy || fftOn || (!history.empty() && app.sim.time<history.back().stamp))
            history.clear();
        else if (!stopped && !xs.empty() && (history.empty() || app.sim.time>history.back().stamp)) {
            history.push_back({app.sim.time,xs,channels});
            while (history.size()>80 || (utility.persistence>0 && app.sim.time-history.front().stamp>utility.persistence))
                history.pop_front();
        }
    }
    void drawCursors(Rect grid) {
        bool gate=menu.page=="Measure" && gating;
        if (!gate && !cursorType) return;
        auto& g=app.g;
        bool time=gate || cursorType==2;
        auto& c=time?times:levels;
        auto& in=app.in;
        double at=time?(in.mouse.x-grid.x)/grid.w:(in.mouse.y-grid.y)/grid.h;
        if ((menu.page=="Cursor" || gate) && app.ui.hotRect(grid) && in.pressed) {
            cursor=std::abs(c[0]-at)<=std::abs(c[1]-at)?0:1;
            menu.selected=gate?0:cursor+3;
            gateCursor=cursor;
            menu.choices.clear();
        }
        if (cursor>=0) {
            c[cursor]=std::clamp(at,0.,1.);
            if (!in.down) cursor=-1;
        }
        for (int i=0;i<2;++i) {
            float x=grid.x+grid.w*c[i],y=grid.y+grid.h*c[i];
            auto a=time?Vec2{x,grid.y}:Vec2{grid.x,y};
            auto b=time?Vec2{x,grid.b()}:Vec2{grid.r(),y};
            if ((gate?gateCursor:menu.selected-3)==i) g.line(a,b,1,white);
            else g.dashedLine(a,b,1,4,4,white);
        }
        if (menu.page!="Cursor") return;
        bool freq=source==3;
        auto val=[&](double f) { return time?f:freq?20-80*f:((.5-f)*8-position(source))*scale(source); };
        auto& axis=source>=4?refs[source-4].x:xs;
        auto r=bench::cursors(axis,signal(source),source>=4?refs[source-4].span:span,
                              source>=4?refs[source-4].delay:delay,val(c[0]),val(c[1]),time);
        if (freq && !fft.db.empty()) {
            double step=fft.rate*.5;
            const int z[]={1,2,5,10};
            step/=z[zoom];
            r.t1=pan+c[0]*step; r.t2=pan+c[1]*step;
            r.dt=std::abs(r.t1-r.t2);
            r.v1=time?fft.db[std::min(fft.db.size()-1,size_t(r.t1/fft.binHz))]:val(c[0]);
            r.v2=time?fft.db[std::min(fft.db.size()-1,size_t(r.t2/fft.binHz))]:val(c[1]);
            r.dv=std::abs(r.v2-r.v1);
        }
        auto value=[&](double v) { return std::isfinite(v)?freq?num(v,1)+"dB":formatSI(v*factor(source),unit(source)):"--"; };
        auto stamp=[&](double t) { return std::isfinite(t)?formatSI(t,freq?"Hz":"s"):"--"; };
        menu.rows[2]={"Δ",time?stamp(r.dt)+"\n"+(freq?"":(r.hz>0?formatSI(r.hz,"Hz"):"--")+"\n")+value(r.dv):value(r.dv)};
        for (int i=0;i<2;++i) menu.rows[3+i].value=(time?stamp(i?r.t2:r.t1)+"\n":"")+value(i?r.v2:r.v1);
    }

    void lcd(tek::Face& face) {
        // 800 x 480 pixels. See 3GW-30004-6 screen captures, especially Measure.
        auto& g=app.g;
        auto panel=face.rect(84,171,285,172);
        float s=panel.w/800;
        auto r=[&](float x,float y,float w,float h){ return Rect(panel.x+x*s,panel.y+y*s,w*s,h*s); };
        auto txt=[&](float x,float y,std::string text,Color color,float size=18,int align=0,float width=800) {
            auto center=r(x,y,0,0).center();
            float px=size*s;
            if (g.textWidth(text,px)>width*s) px*=width*s/g.textWidth(text,px);
            g.text(center,text,px,color,align);
        };
        constexpr auto blue=rgba(63,76,148), keyBlue=rgba(86,134,228), hover=rgba(137,171,253), black=rgba(8,5,9);
        g.pushClip(panel);
        g.fillRect(panel,blue);
        bool side=!menu.page.empty();
        float end=side?694:800;
        bool table=!selected.empty() && !fftOn && !utility.xy && !scan;
        int rows=table?int((selected.size()+1)/2):0;
        float bottom=425-21*rows;
        Rect grid=r(21,19,end-24,bottom-20);
        g.fillRect(grid,black);
        auto status=app.sim.scopeStatus.find(pid);
        std::string trigger=status==app.sim.scopeStatus.end()?"":triggerName(status->second.trigger);
        txt(1,8,"Tek",white,18);
        txt(153,9,peak?"Peak":props["acquire"]=="Average"?"Avg "+props["averages"]:"Sample",white,15);
        txt(316,9,stopped?"Stop":trigger,stopped?red:rgba(27,255,96),17);
        txt(455,9,"M Pos: "+formatSI(delay,"s"),white,16);
        for (int i=0;i<=10;++i) {
            float x=grid.x+i*grid.w/10;
            g.dashedLine({x,grid.y},{x,grid.b()},.85f,1,5,rgba(112,107,112));
        }
        for (int i=0;i<=8;++i) {
            float y=grid.y+i*grid.h/8;
            g.dashedLine({grid.x,y},{grid.r(),y},.85f,1,5,rgba(112,107,112));
        }
        auto gray=rgba(119,117,119);
        auto center=grid.center();
        g.line({grid.x,center.y},{grid.r(),center.y},.8f,gray);
        g.line({center.x,grid.y},{center.x,grid.b()},.8f,gray);
        for (int i=1;i<50;++i) {
            float x=grid.x+i*grid.w/50;
            g.line({x,center.y-3*s},{x,center.y+3*s},.9f,gray);
        }
        for (int i=1;i<40;++i) {
            float y=grid.y+i*grid.h/40;
            g.line({center.x-3*s,y},{center.x+3*s,y},.9f,gray);
        }
        if (!scan && !fftOn && !utility.xy) {
            float x=grid.x+(.5-delay/span)*grid.w;
            g.fillConvex({{x-7*s,grid.y},{x+7*s,grid.y},{x,grid.y+9*s}},orange);
            float y=center.y-(bench::setting(props,"level",0,-300,300)/scale(trig)+position(trig))*grid.h/8;
            y=std::clamp(y,grid.y,grid.b());
            g.fillConvex({{grid.r(),y},{grid.r()+10*s,y-7*s},{grid.r()+10*s,y+7*s}},orange);
        }
        auto plot=[&](const Samples& x,const Samples& y,Rect region,double div,double shift,Color color,double zoomX=1.,double focus=.5) {
            if (x.size()!=y.size() || y.empty()) return;
            std::vector<Vec2> line;
            auto flush=[&] {
                if (utility.xy) g.polyline(line,1.3f,color);
                else bench::plotTrace(g,line,1.4f,color);
                line.clear();
            };
            g.pushClip(region);
            for (size_t i=0;i<y.size();++i) {
                if (i && (!utility.xy || triggerView) && x[i]<x[i-1]) {
                    flush();
                }
                Vec2 p(region.x+region.w*(.5+zoomX*(x[i]-focus)),region.center().y-region.h*(shift+y[i]/div)/8);
                if (utility.dots) g.fillCircle(p,.85f,color);
                else line.push_back(p);
            }
            flush();
            g.popClip();
        };
        if (!triggerView) for (auto& old:history) for (int k=0;k<2;++k)
            if (visible(k)) plot(old.x,old.y[k],grid,scale(k),position(k),withAlpha(traceColors[k],42));
        if (triggerView) {
            const auto& traces=app.sim.scopeTrigger;
            if (traces.count(pid)) plot(xs,traces.at(pid),grid,scale(trig),position(trig),traceColors[trig]);
        } else if (utility.xy) {
            Samples axis=channels[0];
            for (auto& v:axis) v=.5+(v/scale(0)+position(0))/10;
            plot(axis,channels[1],grid,scale(1),position(1),cyan);
        } else {
            for (int k=0;k<3;++k) {
                if (!visible(k) || (fftOn && (!overlay || k!=fftCh))) continue;
                auto color=traceColors[k];
                double div=scale(k), offset=position(k);
                if (magnify) {
                    Rect overview(grid.x,grid.y,grid.w,grid.h*.2f);
                    g.fillRect({overview.x+float(zoomCenter-.5/zoomFactor)*grid.w,overview.y,float(grid.w/zoomFactor),overview.h},withAlpha(blue,115));
                    plot(xs,signal(k),overview,div,offset,color);
                    plot(xs,signal(k),{grid.x,overview.b()+5*s,grid.w,grid.h*.8f-5*s},div,offset,color,zoomFactor,zoomCenter);
                } else plot(xs,signal(k),grid,div,offset,color);
                float y=bottom/2+9-offset*grid.h/(8*s);
                g.fillRect(r(1,y-8,18,16),color);
                txt(10,y,k==2?"M":std::to_string(k+1),black,15,1);
            }
            for (auto& ref:refs) if (ref.visible) plot(ref.x,ref.y,grid,ref.scale,ref.shift,white);
            if (fftOn && !fft.db.empty()) {
                const int z[]={1,2,5,10};
                double shown=fft.rate*.5/z[zoom];
                pan=std::clamp(pan+app.ui.wheelSteps("fft-pan",grid)*shown/10,0.,fft.rate*.5-shown);
                Samples axis(fft.db.size());
                for (size_t i=0;i<axis.size();++i) axis[i]=(i*fft.binHz-pan)/shown;
                plot(axis,fft.db,grid,10,2,red);
                txt(25,410,"FFT  "+formatSI(shown/10,"Hz")+"/div    10dB/div    "+windows[window]+"   "+formatSI(fft.rate,"S/s"),red,17,0,end-30);
            }
            drawCursors(grid);
        }
        for (int i=0;table && i<int(selected.size());++i) {
            auto [k,id]=selected[i];
            float x=(i/3)*end/2, y=bottom+(i%3)*21;
            if (rows<3) { x=(i%2)*end/2; y=bottom+(i/2)*21; }
            g.fillRect(r(x,y,end/2-1,21),black);
            txt(x+7,y+10,sources[k]+"  "+bench::measurementName(id),traceColors[k],18,0,end*.29);
            txt(x+end/2-10,y+10,measurement(k,id),traceColors[k],18,2,end*.18);
        }
        functions.draw(g,grid);
        utility.draw(g,grid);
        if (menu.page=="Snapshot Data") {
            g.fillRect(grid,black);
            txt(32,38,"Snapshot   "+sources[snapshot],white,19);
            for (int i=0;i<bench::measurementCount;++i) {
                float x=30+i/17*330, y=65+i%17*20;
                txt(x,y,bench::measurementName(i),white,17);
                txt(x+308,y,measurement(snapshot,i),traceColors[snapshot],17,2,145);
            }
        }
        g.fillRect(r(1,432,end-2,21),black);
        for (int k=0;k<2;++k) if (visible(k)) {
            auto n=std::to_string(k+1);
            auto id=props["invert"+n]=="On"?"-"+n:n;
            txt(8+154*k,442,id+"  "+formatSI(scale(k)*factor(k),unit(k))+(props["bw"+n]=="20MHz"?" B":""),traceColors[k],18,0,146);
        }
        txt(324,442,"M "+formatSI(span/10,"s"),white,18);
        txt(480,442,std::to_string(trig+1)+(props["slope"]=="Rising"?" / ":" \\ ")+formatSI(bench::setting(props,"level",0,-300,300)*factor(trig),unit(trig)),traceColors[trig],17,0,108);
        if (readings[trig].hz>0) txt(end-5,442,formatSI(readings[trig].hz,"Hz"),traceColors[trig],17,2,94);
        g.fillRect(r(1,456,798,21),black);
        txt(6,466,SDL_GetTicks()<messageUntil?message:triggerView?"Trigger View":utility.localized(menu.prompt),white,17,0,785);
        if (side) {
            auto translated=menu;
            utility.localize(translated);
            const auto& menu=translated;
            txt(748,12,menu.title,white,17,1,97);
            for (int i=0;i<5;++i) {
                auto& row=menu.rows[i];
                if (row.label.empty()) continue;
                Rect button=r(697,25+i*81,102,79);
                g.fillRoundRect(button,3*s,menu.selected==i?hover:keyBlue);
                g.strokeRoundRect(button,3*s,1,menu.selected==i?orange:black);
                std::string lines=row.label+(row.value.empty()?"":"\n"+row.value);
                int count=1+std::count(lines.begin(),lines.end(),'\n');
                for (int j=0;j<count;++j) {
                    auto pos=lines.find('\n');
                    txt(748,64+i*81+(j-(count-1)*.5f)*18,lines.substr(0,pos),black,18,1,97);
                    if (pos!=std::string::npos) lines.erase(0,pos+1);
                }
            }
            if (!menu.choices.empty()) {
                int count=int(menu.choices.size()), rows=std::min(12,count);
                int first=std::clamp(menu.highlight-rows/2,0,count-rows);
                float y=std::clamp(22.f+81*menu.selected-15*rows,2.f,395.f-30*rows);
                auto popup=r(531,y,161,39+30*rows);
                g.fillRect(popup,blue); g.strokeRect(popup,1,orange);
                txt(611,y+18,menu.caption,white,18,1,154);
                for (int i=0;i<rows;++i) {
                    int n=first+i;
                    auto color=menu.highlight==n?hover:keyBlue;
                    float top=y+38+30*i;
                    g.fillRect(r(534,top,155,29),color);
                    if (this->menu.page=="Measure" && n<bench::measurementCount &&
                        std::find(selected.begin(),selected.end(),Measurement{measurementSource,bench::measurementOrder[n]})!=selected.end())
                        txt(544,top+14,"✓",white,18,1);
                    txt(615,top+14,menu.choices[n],black,17,1,126);
                }
                if (rows<count) g.fillRect(r(683,y+38+first*30.f*rows/count,4,30.f*rows*rows/count),white);
            }
        }
        if (utility.backlight<100) g.fillRect(panel,withAlpha(black,230*(100-utility.backlight)/100));
        g.popClip();
        functions.usb.capture(g,r(0,0,800,480));
    }
    void draw(Rect body) {
        const auto* p=app.doc.part(pid);
        if (!p || p->type!="tbs1052b" || app.readOnly) { app.ui.closeInstrumentWindow(); return; }
        props=p->effectiveProps();
        auto mode=app.activeSimulator().acquisition(pid);
        stopped=!app.simOn || mode==Mode::Stop;
        span=10*bench::timeDiv(props); delay=bench::delay(props);
        trig=props["trigger"]=="CH2";
        scan=span>=1 && props["triggerMode"]!="Normal" && mode==Mode::Run;
        peak=span>=.05 && props["acquire"]=="Peak Detect";
        auto& sim=app.sim;
        xs.clear(); channels={}; readings={}; noise={};
        if (app.simOn && sim.scope.count(pid) && sim.scopeX.count(pid)) {
            xs=sim.scopeX.at(pid); std::copy_n(sim.scope.at(pid).begin(),2,channels.begin());
            if (sim.scopeReadings.count(pid)) std::copy_n(sim.scopeReadings.at(pid).begin(),2,readings.begin());
            if (sim.scopeStatus.count(pid)) {
                std::copy_n(sim.scopeStatus.at(pid).noiseRms.begin(),2,noise.begin());
                peak=sim.scopeStatus.at(pid).peak;
            }
        }
        tek::Face face(app.g,app.ui,app.in,body);
        controls(face);
        update();
        lcd(face);
    }
};
} // namespace

void App::openScope(int pid) {
    auto scope=std::make_shared<TekScope>(*this,pid);
    ui.openInstrumentWindow(pid,"tbs1052b","Tektronix TBS1052B / "+doc.part(pid)->label,
                            1244,656,[scope](Rect body){ scope->draw(body); });
}

#include "bench_sds.inc"
