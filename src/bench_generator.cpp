#include "app.h"
#include "bench.h"
#include "i18n.h"
#include "sdg_panel.h"
#include <cstdio>
#include <map>
#include <memory>

namespace {
enum class Page { Parameter, Waves, Waves2, Sweep, Sweep2, Mod, ModType, ModType2, Shape, Burst, Burst2,
                  Utility, Utility2, Test, SelfTest, ScreenTest, KeyTest, LedTest, System, System2, SystemInfo, Help, Topic, Format, Output, Output2, Copy, Store, Store2, ArbType, Arb, ArbData };
struct GeneratorPanel {
    int channel=0, decade=0, selection=0;
    Page page=Page::Parameter;
    bool period=false, levels=false, centerSpan=false, duty=false, fall=false;
    bool turning=false, circular=false, factory=false, comma=false;
    int separator=1, testIndex=0, tested=-1, dialCount=0;
    bool rms[2]{};
    bool saveData=false;
    bool chinese=false, beeper=true, audioAttempted=false, audioInit=false;
    int saver=0, starts=0, topic=0;
    Uint64 lastKey=SDL_GetTicks();
    bool wasOn=false;
    SDL_AudioStream* audio=nullptr;
    ~GeneratorPanel() {
        if (audioInit && SDL_WasInit(SDL_INIT_AUDIO)) {
            if (audio) SDL_DestroyAudioStream(audio);
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
    }
    void click() {
        if (!beeper) return;
        // The manual specifies the on/off control, not pitch or duration.
        if (!audioAttempted) {
            audioAttempted=true;
            audioInit=SDL_InitSubSystem(SDL_INIT_AUDIO);
            if (!audioInit) return;
            const SDL_AudioSpec spec{SDL_AUDIO_F32,1,24000};
            audio=SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,nullptr,nullptr);
            if (audio) SDL_ResumeAudioStreamDevice(audio);
        }
        if (!audio || SDL_GetAudioStreamQueued(audio)>0) return;
        float tone[720];
        for (int i=0;i<720;++i) tone[i]=.045f*std::sin(i*.5235988f)*std::sin(i*.004363323f);
        SDL_PutAudioStreamData(audio,tone,sizeof tone);
    }
    void defaults() {
        comma=false; separator=1; beeper=true; saver=0;
        levels=period=centerSpan=duty=fall=rms[0]=rms[1]=false;
        channel=0;
        menu(Page::Parameter);
    }
    std::string savedArb;
    float startY=0, angle=0, travel=0, rotation=0;
    std::string entry;
    Props saved;
    void select(int item) { selection=item; entry.clear(); decade=0; turning=false; }
    void menu(Page next,int item=0) { page=next; select(item); }
};

std::string number(double v) {
    char b[48];
    std::snprintf(b,sizeof b,"%.12g",v);
    return b;
}

struct Field {
    std::string name, key, unit;
    double value=0;
    int exponent=0;
};
struct Soft {
    std::string name, second;
    bool selected=false, lower=false;
    Soft()=default;
    Soft(std::string a, std::string b="", bool sel=false, bool low=false)
        : name(std::move(a)),second(std::move(b)),selected(sel),lower(low) {}
};

void digit(std::string& entry,char key) {
    if (key=='-') {
        if (!entry.empty() && entry.front()=='-') entry.erase(0,1);
        else entry.insert(0,1,'-');
    } else if (entry.size()<14) {
        if (key=='.') {
            if (entry.find('.')!=std::string::npos) return;
            if (entry.empty() || entry=="-") entry+='0';
        }
        entry+=key;
    }
}

constexpr const char* presetNames[]={"StairUp","StairDn","StairUD","Trapezia","Pulse","Npulse","UpRamp","DnRamp"};
std::string arbPreset(int i) {
    constexpr const char* points[] = {
        "-1,-1,-.5,-.5,0,0,.5,.5,1,1","1,1,.5,.5,0,0,-.5,-.5,-1,-1",
        "-1,-.5,0,.5,1,.5,0,-.5","-1,-1,1,1,1,-1","1,1,-1,-1,-1,-1",
        "-1,-1,1,1,1,1","-1,-.75,-.5,-.25,0,.25,.5,.75,1","1,.75,.5,.25,0,-.25,-.5,-.75,-1"};
    return points[i];
}
} // namespace

void App::openGenerator(int pid) {
    const auto* generator = doc.part(pid);
    if (!generator || generator->type!="sdg1032x" || readOnly) return;
    auto panel = std::make_shared<GeneratorPanel>();
    ui.openInstrumentWindow(pid,"sdg1032x","SIGLENT SDG1032X / "+generator->label,1073,617,
        [this,pid,panel](Rect body) {
        const auto* part=doc.part(pid);
        if (!part || part->type!="sdg1032x" || readOnly) { ui.closeInstrumentWindow(); return; }
        const bool zh=i18n::lang()=="zh-CN";
        const float s=std::min({ui.s,body.w/1037,body.h/543});
        if (s<=0) return;
        body.x+=(body.w-1037*s)/2;
        body.y+=(body.h-543*s)/2;
        using F=sdg::Face;
        F f{ui,g,body,s};
        f.frame();
        auto& st=*panel;
        Props props=part->effectiveProps();
        const bool powered=props["mains"]!="Off";
        const auto now=SDL_GetTicks();
        if (powered && !st.wasOn) { ++st.starts; st.lastKey=now; }
        st.wasOn=powered;
        if (f.key(111,394,26,58)) {
            st.menu(Page::Parameter);
            Props power{{"mains",powered?"Off":"On"},{"enable1","Off"},{"enable2","Off"}};
            if (!powered && st.factory) { power=mergedProps("sdg1032x",{}); st.defaults(); }
            setPartProps(pid,power);
            return;
        }
        auto unsupported=[&] { ui.toast(zh?"当前仿真未实现此功能":"This instrument function is not simulated."); };
        const bool keyboard=powered && !ui.hasDialog() && !ui.editingText() && !in.cmd() && !in.down && !st.turning;
        constexpr int minutes[]={0,1,5,15,30,60,120,300};
        constexpr const char* durations[]={"Off","1min","5min","15min","30min","1hour","2hour","5hour"};
        const bool asleep=powered && st.saver && now-st.lastKey>=60000u*minutes[st.saver] && !st.turning;
        const bool info=st.page==Page::SystemInfo;
        f.consumeKeys=asleep||info;
        f.onKey=[&] {
            st.lastKey=now;
            if (powered && !asleep) st.click();
            if (info && !asleep) st.menu(Page::System2);
        };
        const int ch=st.channel;
        const auto n=std::to_string(ch+1);
        const bench::Channel sig(props,ch);
        const bool pulse=sig.wave=="Pulse", noise=sig.wave=="Noise", dc=sig.wave=="DC";
        const bool ramp=sig.wave=="Triangle", arb=sig.wave=="Arb", square=sig.wave=="Square";
        const bool periodic=!dc&&!noise, mod=sig.modulation!="Off";
        const std::string mode=sig.modulation;
        // External edits (undo, MCP) can change the active mode while this
        // window remains open. Never show controls for stale parameters.
        if ((st.page==Page::Sweep || st.page==Page::Sweep2) && !sig.sweeping) st.menu(Page::Parameter);
        if ((st.page==Page::Mod || st.page==Page::ModType || st.page==Page::ModType2 || st.page==Page::Shape) && !mod)
            st.menu(Page::Parameter);
        if ((st.page==Page::Burst || st.page==Page::Burst2) && !sig.burst) st.menu(Page::Parameter);
        if ((st.page==Page::Arb || st.page==Page::ArbData || st.page==Page::ArbType) && !arb) st.menu(Page::Parameter);
        const auto menu=st.page;
        auto set=[&](const std::string& key,const std::string& value) { setPartProp(pid,key+n,value); };
        auto editMode=[&](std::string sweep,std::string modulation,std::string burst,Page page) {
            setPartProps(pid,{{"sweep"+n,sweep},{"mod"+n,modulation},{"burst"+n,burst}});
            st.menu(page);
        };
        auto toggle=[&](Page page,Page sub) {
            return menu==page || menu==sub;
        };
        const bool sweepPage=toggle(Page::Sweep,Page::Sweep2);
        const bool burstPage=toggle(Page::Burst,Page::Burst2);
        const bool modPage=menu==Page::Mod || menu==Page::ModType || menu==Page::ModType2 || menu==Page::Shape;
        // EN01J figs. 2-58 to 2-60. Self-test consumes the controls without
        // changing the channels, including when an Output button is pressed.
        const bool testing=menu==Page::ScreenTest||menu==Page::KeyTest||menu==Page::LedTest;
        int hit=-1;
        auto functionKey=[&](int index,float x,float y,float w,float h,const std::string& title,
                             uint32_t color,float px,const std::string& lower="") {
            if (testing && ((index>=12&&index<=14)||index>=22)) {
                const int lit=st.tested;
                color=lit==index?(index==23?F::yellow:F::lit):F::soft;
            }
            if (!f.key(x,y,w,h,title,color,px,lower)) return false;
            hit=index;
            return !testing&&powered;
        };
        auto backlight=[&](bool on){return powered&&on ? F::lit:F::soft;};
        if (functionKey(12,613,349,39,24,"Mod",backlight(mod),11)) {
            if (!periodic) unsupported();
            else if (modPage) editMode("Off","Off","Off",Page::Parameter);
            else editMode("Off",mod?mode:pulse?"PWM":"AM","Off",Page::Mod);
            return;
        }
        if (functionKey(13,668,349,39,24,"Sweep",backlight(sig.sweeping),11)) {
            if (!periodic||pulse) unsupported();
            else if (sweepPage) editMode("Off","Off","Off",Page::Parameter);
            else editMode(sig.logarithmic?"Log":"Linear","Off","Off",Page::Sweep);
            return;
        }
        if (functionKey(14,722,349,39,24,"Burst",backlight(sig.burst),11)) {
            if (!periodic) unsupported();
            else if (burstPage) editMode("Off","Off","Off",Page::Parameter);
            else editMode("Off","Off","NCycle",Page::Burst);
            return;
        }
        if (functionKey(15,613,387,39,25,"Para-",F::soft,10,"meter")) st.menu(Page::Parameter);
        if (functionKey(16,668,387,39,25,"Utility",F::soft,11)) st.menu(Page::Utility);
        if (functionKey(17,722,387,39,25,"Store",F::soft,10,"Recall")) st.menu(Page::Store);
        if (functionKey(18,621,426,54,24,"Waveforms",F::soft,10)) st.menu(Page::Waves);
        if (functionKey(19,715,426,54,24,"Ch1/Ch2",rgba(154,191,213),11)) {
            st.channel^=1; st.menu(Page::Parameter);
            st.levels=st.period=st.centerSpan=st.duty=st.fall=false;
        }
        for (int k=0;k<2;++k) {
            auto suffix=std::to_string(k+1);
            const auto out=bench::Channel(props,k);
            float x=k?894:798;
            if (functionKey(22+k,x,340,40,24,"Output",out.enabled?(k?rgba(255,242,113):F::lit):F::soft,10)) {
                if (SDL_GetTicks()-in.pressTime>=2000) setPartProp(pid,"load"+suffix,out.load==0?"50":"HiZ");
                else if (out.invalidArb) ui.toast(zh?"任意波数据无效":"Invalid arbitrary waveform");
                else setPartProps(pid,{{"enable"+suffix,out.enabled?"Off":"On"},{"wave"+suffix,out.wave=="Off"?"Sine":out.wave}});
                return;
            }
            if (!testing) ui.tooltip(f.r(x-20,328,40,24),zh?"按住 2 秒切换 HiZ 与 50 Ω":"Hold 2 s for HiZ / 50 Ω");
        }
        char typed=0;
        for (int k=0;k<12;++k) {
            auto c="789456123.0-"[k];
            if (f.key(613+54*(k%3),169+43*(k/3),35,20,c=='-'?"+/-":std::string(1,c),F::plastic,14)) typed=c;
        }
        bool left=f.key(815,288,39,21,"◀",rgba(154,154,151),15);
        bool right=f.key(876,288,39,21,"▶",rgba(154,154,151),15);
        int soft=-1;
        for (int k=0;k<6;++k) if (f.key(186+67*k,442,42,22)) soft=k;
        if (keyboard && !in.keys.empty()) st.lastKey=now;
        if (!powered || asleep || info || menu!=st.page || ch!=st.channel) {
            f.dial(st.rotation);
            if (powered && info && !asleep) f.info(st.starts,st.chinese);
            return;
        }

        const double factor=sig.loadFactor();
        const bool clock=sig.trueArb&&!sig.invalidArb;
        const bool period=!clock&&st.period, rate=clock&&!st.period;
        const bool convertible=sig.wave=="Sine"||square||ramp;
        const bool rms=convertible&&st.rms[ch];
        const double ppPerRms=square?2.:ramp?std::sqrt(12.):std::sqrt(8.);
        std::array<Field,6> base{};
        if (dc) base[2]={"DC Offset","offset","V",sig.offset*factor,-1};
        else if (noise) {
            base[1]={"Stdev","stdev","V",sig.stdev*factor,-2};
            base[2]={"Mean","offset","V",sig.offset*factor,-1};
        } else {
            base[0]=rate?Field{"SRate","hz","Sa/s",sig.hz*sig.points.size()}:
                period?Field{"Period","hz","s",1/sig.hz,-6}:Field{"Frequency","hz","Hz",sig.hz};
            base[1]=st.levels?Field{"HighLevel","vpp","V",(sig.offset+sig.peak)*factor,-1}:
                Field{"Amplitude","vpp",rms?"Vrms":"Vpp",2*sig.peak*factor/(rms?ppPerRms:1.),-1};
            base[2]=st.levels?Field{"LowLevel","offset","V",(sig.offset-sig.peak)*factor,-1}:
                Field{"Offset","offset","Vdc",sig.offset*factor,-1};
            base[3]={"Phase","phase","°",sig.phase*360};
            if (ramp) base[4]={"Symmetry","symmetry","%",sig.symmetry*100};
            if (square) base[4]={"Duty","duty","%",sig.duty*100};
            if (pulse) {
                base[3]=st.duty?Field{"DutyCycle","duty","%",sig.duty*100}:Field{"Pulse Width","duty","s",sig.duty/sig.hz,-6};
                base[4]=st.fall?Field{"Fall Edge","fall","s",sig.fall,-9}:Field{"Rise Edge","rise","s",sig.rise,-9};
                base[5]={"Delay","delay","s",sig.delay,-6};
            }
        }
        std::array<Field,6> extra{};
        const auto mid=(sig.sweepStart+sig.sweepStop)/2, span=sig.sweepStop-sig.sweepStart;
        if (sig.sweeping) {
            extra[0]={"Sweep Time","sweepTime","s",sig.sweepTime,-3};
            extra[1]=st.centerSpan?Field{"CenterFreq","sweepStart","Hz",mid}:Field{"Start Freq","sweepStart","Hz",sig.sweepStart};
            extra[2]=st.centerSpan?Field{"Freq Span","sweepStop","Hz",span}:Field{"Stop Freq","sweepStop","Hz",sig.sweepStop};
        } else if (sig.burst) {
            if (menu==Page::Burst2) extra[2]={"Trig Delay","burstDelay","s",sig.burstDelay,-9};
            else {
                extra[0]={"Start Phase","burstPhase","°",sig.burstPhase};
                extra[1]={"Cycles","burstCycles","Cycle",sig.burstCycles};
                extra[2]={"Burst Period","burstPeriod","s",sig.burstPeriod,-3};
            }
        } else if (mod) {
            if (mode=="AM") extra[1]={"AM Depth","modDepth","%",sig.depth};
            if (mode=="FM") extra[2]={"Freq Dev","fmDev","Hz",sig.fmDev};
            if (mode=="PM") extra[2]={"Phase Dev","pmDev","°",sig.pmDev};
            if (mode=="FSK") extra[2]={"Hop Freq","hop","Hz",sig.hop};
            if (mode=="PWM") extra[2]={"Width Dev","pwmDev","s",sig.pwmDev,-6};
            bool keyed=mode=="FSK"||mode=="ASK"||mode=="PSK";
            auto name=keyed?"Key Freq":mode=="DSB-AM"?"DSB Freq":mode+" Freq";
            extra[extra[2].name.empty()?2:1]={name,"modFreq","Hz",sig.modFreq};
        }
        bool parameter=menu==Page::Parameter, output=menu==Page::Output;
        if (parameter && base[st.selection].key.empty()) st.select(dc?2:noise?1:0);
        if (menu==Page::Mod && extra[st.selection].key.empty()) st.select(extra[1].key.empty()?2:1);
        Field edit=parameter?base[st.selection]:output?Field{"Load","load","Ω",sig.load==0?50:sig.load}:
            (menu==Page::Sweep || menu==Page::Burst || menu==Page::Burst2 || menu==Page::Mod)?extra[st.selection]:Field{};
        const bool numeric=!edit.key.empty();
        auto apply=[&](double value) {
            if (!std::isfinite(value)) return;
            if (edit.key=="load") { set("load",number(std::clamp(value,50.,100000.))); return; }
            if (sig.sweeping && !parameter && st.centerSpan && st.selection>=1) {
                double center=mid, half=span/2;
                if (st.selection==1) center=std::clamp(value,sig.minimumHz+half,std::max(sig.minimumHz+half,sig.maximumHz-half));
                else half=std::clamp(value/2,0.,std::max(0.,std::min(center-sig.minimumHz,sig.maximumHz-center)));
                setPartProps(pid,{{"sweepStart"+n,number(center-half)},{"sweepStop"+n,number(center+half)}});
                return;
            }
            if (edit.key=="sweepStart") value=std::min(value,sig.sweepStop);
            if (edit.key=="sweepStop") value=std::max(value,sig.sweepStart);
            if (edit.key=="hz") {
                if (value<=0) return;
                value=period?1/value:rate?value/sig.points.size():value;
            }
            if (edit.key=="duty" && pulse && !st.duty) value*=sig.hz*100;
            if (parameter && (st.selection==1 || st.selection==2)) {
                value/=factor;
                if (st.selection==1 && !st.levels && rms) value*=ppPerRms;
                if (st.levels && periodic) {
                    double hi=sig.offset+sig.peak,lo=sig.offset-sig.peak,limit=sig.voltageLimit();
                    if (st.selection==1) hi=std::clamp(value,std::min(limit,lo+.002),limit);
                    else lo=std::clamp(value,-limit,std::max(-limit,hi-.002));
                    setPartProps(pid,{{"vpp"+n,number(hi-lo)},{"offset"+n,number((hi+lo)/2)}});
                    return;
                }
            }
            auto trial=props;
            trial[edit.key+n]=number(value);
            const bench::Channel a(trial,ch);
            const std::pair<const char*,double> normalized[]={{"hz",a.hz},{"vpp",2*a.peak},{"offset",a.offset},
                {"duty",100*a.duty},{"phase",360*a.phase},{"symmetry",100*a.symmetry},{"rise",a.rise},{"fall",a.fall},
                {"delay",a.delay},{"stdev",a.stdev},{"modFreq",a.modFreq},{"fmDev",a.fmDev},{"pmDev",a.pmDev},
                {"modDepth",a.depth},{"hop",a.hop},{"pwmDev",a.pwmDev},{"burstPhase",a.burstPhase},{"burstDelay",a.burstDelay},
                {"burstPeriod",a.burstPeriod},{"burstCycles",a.burstCycles},{"sweepTime",a.sweepTime},
                {"sweepStart",a.sweepStart},{"sweepStop",a.sweepStop}};
            for (const auto& result:normalized) if (result.first==edit.key) {set(edit.key,number(result.second)); break;}
        };
        if (keyboard) {
            left|=in.key(SDLK_LEFT)||in.key(SDLK_BACKSPACE);
            right|=in.key(SDLK_RIGHT);
            if (in.key(SDLK_DELETE)) st.entry.clear();
            if (in.key(SDLK_ESCAPE)&&!st.entry.empty()) {ui.keepSheetOpen();st.entry.clear();}
            for (auto code:in.keys) {
                char c=0;
                if (code>=SDLK_0 && code<=SDLK_9) c='0'+code-SDLK_0;
                if (code>=SDLK_KP_1 && code<=SDLK_KP_9) c='1'+code-SDLK_KP_1;
                if (code==SDLK_KP_0) c='0';
                if (code==SDLK_PERIOD || code==SDLK_KP_PERIOD) c='.';
                if (code==SDLK_MINUS || code==SDLK_KP_MINUS) c='-';
                if (testing && c) typed=c;
                else if (numeric && c) digit(st.entry,c);
            }
        }
        if (typed && numeric) digit(st.entry,typed);
        if (numeric && left && !st.entry.empty()) st.entry.pop_back();
        else if (numeric && st.entry.empty() && (left||right)) st.decade=std::clamp(st.decade+(left?1:-1),-6,6);

        const auto dial=f.r(788,146,118,118);
        const auto delta=in.mouse-dial.center();
        const float angle=std::atan2(delta.y,delta.x);
        bool over=ui.hotRect(dial)&&dist(dial.center(),in.mouse)<59*s;
        if (over && in.pressed && st.entry.empty() && (numeric||menu==Page::Arb||menu==Page::KeyTest||menu==Page::Help)) {
            st.turning=true; st.travel=0; st.angle=angle; st.startY=in.mouse.y;
            st.circular=dist(dial.center(),in.mouse)>30*s;
        }
        int ticks=0;
        if (st.turning) {
            st.travel+=std::remainder(angle-st.angle,6.2831853f);
            st.angle=angle;
            ticks=int(std::round(st.circular ? st.travel/.2617994f:(st.startY-in.mouse.y)/(5*s)));
        } else if (over && st.entry.empty()) ticks=ui.wheelSteps("sdg-dial-"+std::to_string(pid),dial);
        if (over) ui.tooltip(dial,zh?"转动外圈或滚动调值，方向键选位":"Turn the rim or scroll to edit. Arrows select a digit.");
        const bool commit=!st.turning||!in.down||in.released;
        f.dial(st.rotation+ticks*.2617994f);
        if (commit) {st.rotation+=ticks*.2617994f;st.turning=false;}
        if (testing) {
            if (typed) hit=static_cast<int>(std::string("789456123.0-").find(typed));
            if (left||right) hit=left?20:21;
            if (soft>=0) hit=24+soft;
            if (menu==Page::KeyTest) {
                if (hit>=0) {
                    st.tested=hit;
                    st.testIndex=hit==1?st.testIndex+1:0;
                    if (st.testIndex==3) st.menu(Page::SelfTest);
                }
                if (commit && ticks) st.dialCount+=ticks;
                if (ticks || (over&&in.released)) st.tested=ticks<0?30:ticks>0?31:32;
            } else if (typed=='8') st.menu(Page::SelfTest);
            else if (typed=='7') {
                if (menu==Page::LedTest) {
                    const int lights[]={12,13,14,22,23};
                    st.tested=lights[st.testIndex++%5];
                } else st.testIndex=(st.testIndex+1)%5;
            }
            if (menu==Page::ScreenTest) f.screenTest(st.testIndex);
            else f.keyTest(menu==Page::LedTest,st.tested,st.dialCount+(commit?0:ticks));
            return;
        }
        if (ticks) st.lastKey=now;
        if (ticks && numeric) {
            edit.value+=ticks*std::pow(10.,st.decade+edit.exponent);
            if (commit) apply(edit.value);
        }

        // Six blank switches below the display act on the menu immediately above them.
        std::array<Soft,6> keys{};
        auto page=[&](Page first,Page second) {
            keys[5]={"Page",menu==first?"1 / 2  ▶":"2 / 2  ▶"};
            if (soft==5) st.menu(menu==first?second:first,second==Page::Burst2?2:0);
        };
        const bool entering=numeric&&!st.entry.empty();
        if (entering) {
            double scale[5]{};
            auto unit=[&](int k,std::string u,double m) {keys[k]={u};scale[k]=m;};
            if (edit.unit=="Hz"||edit.unit=="Sa/s") {
                const char* prefixes[]={"M","k","","m","µ"};
                for(int k=0;k<5;++k) unit(k,prefixes[k]+edit.unit,std::pow(1000.,2-k));
            } else if (edit.unit=="s") {
                unit(0,"s",1); unit(1,"ms",.001); unit(2,"µs",1e-6); unit(3,"ns",1e-9);
            } else if (edit.unit=="Ω") { unit(0,"Ω",1); unit(1,"kΩ",1000); keys[2]={"HiZ"}; }
            else if (edit.unit=="Vpp" || edit.unit=="Vrms") {
                const double scalePP=rms?1/ppPerRms:1;
                unit(0,"Vpp",scalePP); unit(1,"mVpp",.001*scalePP);
                if (convertible) {
                    unit(2,"Vrms",ppPerRms*scalePP);unit(3,"mVrms",.001*ppPerRms*scalePP);
                }
            } else if (edit.unit=="Vdc"||edit.unit=="V") {unit(0,edit.unit,1);unit(1,"m"+edit.unit,.001);}
            else unit(3,edit.unit,1);
            keys[5]={"Cancel"};
            double multiplier=soft>=0&&soft<5?scale[soft]:0;
            if (keyboard&&(in.key(SDLK_RETURN)||in.key(SDLK_KP_ENTER))) multiplier=1;
            if (soft==5) st.entry.clear();
            else if (edit.unit=="Ω"&&soft==2) {set("load","HiZ");st.entry.clear();}
            else if (multiplier && st.entry!="-") {
                apply(std::strtod(st.entry.c_str(),nullptr)*multiplier);
                st.entry.clear();
            }
        } else if (parameter) {
            if (dc) keys[2]={"Offset"};
            else if (noise) {keys[1]={"Stdev"};keys[2]={"Mean"};}
            else {
                keys[0]=clock?Soft("SRate","Frequency",false,st.period):Soft("Frequency","Period",false,st.period);
                keys[1]={"Amplitude","HighLevel",false,st.levels};
                keys[2]={"Offset","LowLevel",false,st.levels};
                keys[3]={"Phase"};
                if (pulse) {
                    keys[3]={"PulWidth","DutyCycle",false,st.duty};
                    keys[4]={"Rise","Fall",false,st.fall};keys[5]={"Delay"};
                } else if (ramp) keys[4]={"Symmetry"};
                else if (square) keys[4]={"DutyCycle"};
                else if (arb) {keys[4]={"Arb Mode",clock?"TrueArb":"DDS"};keys[5]={"Arb Type"};}
                else keys[4]={"Harmonic","Off"};
            }
            keys[st.selection].selected=true;
            if (soft>=0 && !base[soft].key.empty()) {
                // Firmware revision 30R1 item 6: change unit without changing output.
                if (soft==1 && convertible && !st.levels && SDL_GetTicks()-in.pressTime>=2000)
                    st.rms[ch]=!st.rms[ch];
                else if (soft==st.selection) {
                    if (!soft) st.period=!st.period;
                    if (soft==1||soft==2) st.levels=!st.levels;
                    if (soft==3&&pulse) st.duty=!st.duty;
                    if (soft==4&&pulse) st.fall=!st.fall;
                }
                st.select(soft);
            } else if (arb&&soft==4) {set("arbMode",clock?"DDS":"TrueArb");st.period=false;st.select(0);}
            else if (arb&&soft==5) st.menu(Page::ArbType);
            else if (soft>=0&&!keys[soft].name.empty()) unsupported();
        } else if (toggle(Page::Waves,Page::Waves2)) {
            const char* names[]={"Sine","Square","Ramp","Pulse","Noise","DC","Arb"};
            int start=menu==Page::Waves?0:5, count=start?2:5;
            for(int k=0;k<count;++k) keys[k]={names[start+k],"",names[start+k]==(ramp?"Ramp":sig.wave)};
            if (soft>=0 && soft<count) {
                auto wave=std::string(names[start+soft]);
                Props next{{"wave"+n,wave=="Ramp"?"Triangle":wave}};
                if (wave=="Pulse"||wave=="Noise"||wave=="DC") next["sweep"+n]="Off";
                if (wave=="Pulse" && !pulse) next["duty"+n]="20";
                if (wave=="Noise" || wave=="DC") next["burst"+n]="Off";
                if (wave=="Noise" || wave=="DC" || pulse!=(wave=="Pulse")) next["mod"+n]="Off";
                setPartProps(pid,next);
                st.period=st.levels=st.duty=st.fall=false;
                st.menu(Page::Parameter);
            }
            page(Page::Waves,Page::Waves2);
        } else if (sweepPage) {
            if (menu==Page::Sweep) {
                keys[0]={"Sweep","Time",st.selection==0};
                keys[1]={"StartFreq","CenterFreq",st.selection==1,st.centerSpan};
                keys[2]={"StopFreq","FreqSpan",st.selection==2,st.centerSpan};
                keys[3]={"Source","Internal"};keys[4]={"Trig Out","Off"};
                if (soft>=0 && soft<3) {
                    if (soft && soft==st.selection) st.centerSpan=!st.centerSpan;
                    st.select(soft);
                } else if (soft==3||soft==4) unsupported();
            } else {
                keys[0]={"Type",sig.logarithmic?"Log":"Linear"};
                keys[1]={"Direction",sig.upDown?"Up/Down":sig.down?"Down":"Up"};
                if (soft==0) {
                    Props next{{"sweep"+n,sig.logarithmic?"Linear":"Log"}};
                    if (sig.upDown) next["sweepDir"+n]="Up";
                    setPartProps(pid,next);
                } else if (soft==1) set("sweepDir",sig.down?(sig.logarithmic?"Up":"UpDown"):sig.upDown?"Up":"Down");
            }
            page(Page::Sweep,Page::Sweep2);
        } else if (menu==Page::Mod) {
            keys[0]={"Type",mode};keys[1]={"Source","Internal"};
            const bool keyed=mode=="ASK"||mode=="PSK"||mode=="FSK";
            int freq=extra[2].key=="modFreq"?2:1;
            const bool one=keyed||mode=="DSB-AM";
            keys[2]=one?Soft(extra[freq].name,"",st.selection==freq):
                Soft(mode=="PWM"?"Width":mode,mode=="AM"?"Depth":"Dev",st.selection==3-freq);
            if (!keyed) keys[3]={"Shape",sig.modShape};
            if (mode=="FSK") keys[3]={"Hop","Freq",st.selection==2};
            if (mode=="PSK") keys[4]={"Polarity","Positive"};
            if (!one) keys[4]={mode,"Freq",st.selection==freq};
            if (soft==0&&!pulse) st.menu(Page::ModType);
            else if (soft==2) st.select(one?freq:3-freq);
            else if (soft==3&&mode=="FSK") st.select(2);
            else if (soft==3&&!keyed) st.menu(Page::Shape);
            else if (soft==4&&!one) st.select(freq);
            else if (soft>=0&&!keys[soft].name.empty()) unsupported();
        } else if (toggle(Page::ModType,Page::ModType2)) {
            const char* types[]={"AM","FM","PM","FSK","ASK","PSK","DSB-AM"};
            const int start=menu==Page::ModType?0:5;
            for(int k=0;k<(start?2:5);++k) keys[k]={types[start+k],"",mode==types[start+k]};
            if (soft>=0 && soft<(start?2:5)) {set("mod",types[start+soft]);st.menu(Page::Mod);}
            page(Page::ModType,Page::ModType2);
        } else if (menu==Page::Shape) {
            const char* shapes[]={"Sine","Square","Triangle","UpRamp","DnRamp","Noise"};
            for(int k=0;k<6;++k) keys[k]={shapes[k],"",sig.modShape==shapes[k]};
            if (soft>=0) {
                if (mode=="FM"&&soft==5) unsupported();
                else {set("modShape",shapes[soft]);st.menu(Page::Mod);}
            }
        } else if (burstPage) {
            if (menu==Page::Burst) {
                keys[0]={"NCycle","Gated"};keys[1]={"Cycles","Infinite",st.selection==1};
                keys[2]={"Start","Phase",st.selection==0};keys[3]={"Burst","Period",st.selection==2};
                keys[4]={"Source","Internal"};
                if (soft>=1&&soft<=3) st.select(soft==1?1:soft==2?0:2);
                else if (soft==0||soft==4) unsupported();
            } else {
                keys[0]={"Trig Delay","",true};keys[1]={"Trig Out","Off"};
                if (soft==1) unsupported();
            }
            page(Page::Burst,Page::Burst2);
        } else if (toggle(Page::Utility,Page::Utility2)) {
            if (menu==Page::Utility) {
                keys[0]={"System"};keys[1]={"Test/Cal"};keys[2]={"Counter"};keys[3]={"Output","Setup"};keys[4]={"CH Copy","Coupling"};
                if (soft==0) st.menu(Page::System);
                else if (soft==1) st.menu(Page::Test);
                else if (soft==3) st.menu(Page::Output);
                else if (soft==4) st.menu(Page::Copy);
                else if (soft>=0 && soft<3) unsupported();
            } else {
                keys[0]={"Interface"};keys[1]={"Sync"};keys[2]={"Clock"};keys[3]={"Phase","Mode"};keys[4]={"OverVoltage","Protection"};
                if (soft>=0&&soft<5) unsupported();
            }
            page(Page::Utility,Page::Utility2);
        } else if (menu==Page::Test) {
            keys[0]={"SelfTest"}; keys[5]={"Return"};
            if (soft==0) st.menu(Page::SelfTest);
            if (soft==5) st.menu(Page::Utility);
        } else if (menu==Page::SelfTest) {
            keys[0]={"ScrTest","",true}; keys[1]={"KeyTest"}; keys[2]={"LEDTest"};
            keys[3]={"BoardTest"}; keys[5]={"Return"};
            if (soft>=0 && soft<=2) {
                st.tested=-1; st.testIndex=st.dialCount=0;
                st.menu(soft==0?Page::ScreenTest:soft==1?Page::KeyTest:Page::LedTest);
            } else if (soft==3) unsupported();
            else if (soft==5) st.menu(Page::Test);
        } else if (toggle(Page::System,Page::System2)) {
            if (soft>=0 && soft<5) st.selection=soft;
            if (menu==Page::System) {
                keys[0]={"Number","Format"};keys[1]={"Language",st.chinese?"简体中文":"English",false,true};
                keys[2]={"PowerOn",st.factory?"Default":"Last",false,true};keys[3]={"Set To","Default"};keys[4]={"Beeper",st.beeper?"On":"Off",false,true};
                if (soft==0) st.menu(Page::Format);
                else if (soft==1) st.chinese=!st.chinese;
                else if (soft==2) st.factory=!st.factory;
                else if (soft==3) {setPartProps(pid,mergedProps("sdg1032x",{}));st.defaults();}
                else if (soft==4) st.beeper=!st.beeper;
            } else {
                keys[0]={"ScrnSvr",durations[st.saver],false,true};keys[1]={"System Info"};keys[2]={"Firmware","Update"};
                keys[3]={"Help"};keys[4]={"UI Style","Classical",false,true};
                if (soft==0) st.saver=(st.saver+1)%8;
                if (soft==1) st.menu(Page::SystemInfo);
                if (soft==2) ui.toast(zh?"未连接固件升级 U 盘":"No USB drive with firmware attached");
                if (soft==3) {st.topic=0;st.menu(Page::Help);}
                if (soft==4) unsupported();
            }
            keys[st.selection].selected=true;
            page(Page::System,Page::System2);
        } else if (menu==Page::Help || menu==Page::Topic) {
            keys[5]={"Cancel"};
            if (menu==Page::Help) {
                keys[0]={"Up","",true}; keys[1]={"Down"}; keys[2]={"Select"};
                const int step=soft==0?-1:soft==1?1:commit?ticks:0;
                st.topic=std::clamp(st.topic+step,0,9);
                if (soft==2 || (keyboard&&in.key(SDLK_RETURN))) st.menu(Page::Topic);
            }
            if (soft==5) st.menu(menu==Page::Topic?Page::Help:Page::System2);
        } else if (menu==Page::Format) {
            keys[0]={"Point",st.comma?",":"."};keys[1]={"Separator",st.separator==1?"Space":st.separator==2?"On":"Off"};keys[4]={"Accept"};
            if (soft==0) st.comma=!st.comma;
            if (soft==1) st.separator=(st.separator+1)%3;
            if (soft==4) st.menu(Page::System);
        } else if (toggle(Page::Output,Page::Output2)) {
            if (output) {
                keys[0]={"Load","",true};keys[1]={"Polarity",sig.inverted?"Invert":"Normal"};
                keys[2]={"EqPhase"};keys[3]={"Wave","Combine"};
                if (soft==1) set("polarity",sig.inverted?"Normal":"Invert");
                else if (soft==2||soft==3) unsupported();
            } else {
                keys[0]={"Amplitude"};keys[1]={"Power-on","State"};
                if (soft==0||soft==1) unsupported();
            }
            page(Page::Output,Page::Output2);
        } else if (menu==Page::Copy) {
            keys[0]={"CH1=>CH2","",st.selection==0};keys[1]={"CH2=>CH1","",st.selection==1};
            keys[4]={"Accept"};keys[5]={"Return"};
            if (soft==0||soft==1) st.select(soft);
            if (soft==4) {
                Props changes;
                for (const auto& field:props) {
                    auto k=field.first;
                    if (k.empty()||k.back()!='1'+st.selection) continue;
                    k.back()='2'-st.selection;
                    if (props.count(k)) changes[k]=field.second;
                }
                setPartProps(pid,changes);
            }
            if (soft>=4) st.menu(Page::Utility);
        } else if (toggle(Page::Store,Page::Store2)) {
            if (menu==Page::Store) {
                keys[0]={"File Type",st.saveData?"Data":"State"};keys[1]={"Save"};keys[2]={"Browse"};
                keys[3]={"Recall"};keys[4]={"Delete"};
                if (soft==0) st.saveData=!st.saveData;
                if (soft==1) {
                    if (st.saveData) st.savedArb=props["arb"+n];
                    else st.saved=props;
                }
                if (soft==3) {
                    if (st.saveData&&!st.savedArb.empty()) setPartProps(pid,{{"wave"+n,"Arb"},{"arb"+n,st.savedArb}});
                    else if (!st.saveData&&!st.saved.empty()) setPartProps(pid,st.saved);
                    else ui.toast(zh?"未保存文件":"No saved file");
                    st.menu(Page::Parameter);
                }
                if (soft==4) {
                    if (st.saveData) st.savedArb.clear();
                    else st.saved.clear();
                }
            } else {
                keys[0]={"Copy"};keys[1]={"Paste"};keys[4]={"Cancel"};
                if (soft==4) st.menu(Page::Store);
                if (soft==0||soft==1) unsupported();
            }
            page(Page::Store,Page::Store2);
        } else if (menu==Page::ArbType) {
            keys[0]={"Built-In"};keys[1]={"Stored","Waveforms"};
            if (soft==0) st.menu(Page::Arb);
            if (soft==1) st.menu(Page::ArbData);
        } else if (menu==Page::Arb) {
            keys[0]={"Common","",true};keys[1]={"Math"};keys[2]={"Engine"};keys[3]={"Window"};keys[4]={"Trigo"};keys[5]={"Page","1 / 2"};
            if (commit && (ticks||left||right)) st.selection=std::clamp(st.selection+ticks+int(right)-int(left),0,7);
            if (commit && !ticks && in.released && over && dial.contains(in.pressPos)) {
                set("arb",arbPreset(st.selection));
                st.menu(Page::Parameter);
            }
            if (soft>0) unsupported();
        } else if (menu==Page::ArbData) {
            keys[0]={"File Type","Data"};keys[2]={"Browse"};keys[3]={"Recall"};keys[4]={"Delete"};keys[5]={"Page","1 / 2"};
            if (soft==5) { st.saveData=true; st.menu(Page::Store2); }
            if (soft==4) st.savedArb.clear();
            if (soft==3 && !st.savedArb.empty()) {set("arb",st.savedArb);st.menu(Page::Parameter);}
            if (soft==2) ui.toast(zh?"在属性面板的 Arb 中编辑采样点":"Edit the sample list under Arb in Properties.");
        }
        // The LCD always shows the selected channel and the two status bars.
        const auto ink=ch?F::yellow:F::green;
        g.fillRect(f.lcd(0,22,480,208),ink);
        g.fillRoundRect(f.lcd(3,29,474,198),5*s,F::black);
        for(int k=0;k<2;++k) {
            const auto sigK=bench::Channel(props,k);
            auto suffix=std::to_string(k+1);
            const auto load=sigK.load==0?"HiZ":formatSI(sigK.load,"Ω");
            auto shape=sigK.wave=="Triangle"?"Ramp":sigK.wave;
            const std::string status=(ch==k?"*CH":"CH")+suffix+":"+shape+"."+(sigK.enabled?"ON":"OFF")+"."+load;
            const std::string modeName=sigK.sweeping?"Sweep":sigK.burst?"Burst":sigK.modulation!="Off"?"Mod":"";
            g.fillRoundRect(f.lcd(240*k,0,239,24),4*s,k?F::yellow:F::green);
            f.txt(10+240*k,13,status,15,F::black,0,modeName.empty()?224:160);
            f.txt(234+240*k,13,modeName,15,F::black,2,57);
        }
        if (menu==Page::Help || menu==Page::Topic) {
            f.help(std::clamp(st.topic+(commit?0:ticks),0,9),menu==Page::Topic,st.chinese);
        } else if (menu==Page::Store||menu==Page::Store2||menu==Page::ArbData) {
            g.fillRect(f.lcd(0,0,480,230),F::black);
            g.fillRect(f.lcd(0,0,480,23),F::white);
            f.txt(8,12,"Addr(C:)   /Local",16,F::black);
            g.fillRect(f.lcd(0,24,480,22),F::blue);
            f.txt(12,35,"Local(C:)");
            const bool data=menu==Page::ArbData || st.saveData;
            if (!data&&!st.saved.empty()) f.txt(26,61,"STATE01.xml");
            if (data&&!st.savedArb.empty()) f.txt(26,61,"ARB01.bin");
        } else {
            // SDG1000X fig. 1-4 is a schematic preview, not scope samples.
            const auto plot=f.lcd(10,39,198,100);
            g.strokeRect(plot,s,rgba(171,171,171));
            g.pushClip(plot);
            g.fillRect(f.lcd(11,89,196,1),ink);
            std::vector<Vec2> line, envelope;
            auto preview=sig;
            if (menu==Page::Arb) {
                preview.points.clear();
                preview.parsePoints(arbPreset(st.selection));
                preview.invalidArb=false;
            }
            preview.enabled=!preview.invalidArb;
            for (int i=0;i<=196;++i) {
                double u=i/196., v=0;
                const double h=sig.upDown?1-std::abs(2*u-1):sig.down?1-u:u;
                if (sig.sweeping) {
                    const double high=sig.sweepLog?std::expm1(sig.sweepLog*h)/std::expm1(sig.sweepLog):h;
                    envelope.push_back(f.lcd(11+i,130-80*high).center());
                    const double cycles=sig.logarithmic&&sig.sweepLog ? 12*std::expm1(sig.sweepLog*h)/std::expm1(sig.sweepLog):5*h+7*h*h;
                    v=std::sin(6.283185307*cycles);
                } else if (noise) v=std::clamp(sig.noise(u*.001)/4,-1.,1.);
                else if (dc) v=sig.offset/10;
                else if (sig.invalidArb) v=0;
                else {
                    const auto time=mod ? u/sig.modFreq : sig.burst ? u*sig.burstPeriod : u/sig.hz;
                    v=(preview.sample(time)-(sig.inverted?-sig.offset:sig.offset))/sig.peak;
                    if (mod && mode!="PSK" && mode!="FSK" && mode!="ASK") {
                        double unused=0;
                        envelope.push_back(f.lcd(11+i,89-40*sig.modulator(time,unused)).center());
                    }
                }
                line.push_back(f.lcd(11+i,89-40*v).center());
            }
            g.polyline(line,1.2f*s,ink);
            if (!envelope.empty()) g.polyline(envelope,1.7f*s,F::white);
            g.popClip();
            g.fillRect(f.lcd(202,40,4,98),F::white);
            g.fillRect(f.lcd(202,70,4,36),ink);
            if (sig.invalidArb) f.txt(18,123,"Invalid Arb",15,F::white);
            auto show=[&](const Field& field,bool hot,float x,float y) {
                if (field.key.empty()) return;
                const float width=x>210?133:121;
                f.txt(x,y,field.name,16,F::white,0,99);
                const auto val=hot?edit.value:field.value;
                const bool hiz=field.key=="load"&&!sig.load&&!ticks;
                int power=0;
                if (val && (field.unit=="Hz"||field.unit=="Sa/s"||field.unit=="s"||field.unit=="Ω"||field.unit[0]=='V'))
                    power=std::clamp(int(std::floor(std::log10(std::abs(val))/3))*3,-9,6);
                const char* prefixes[]={"n","µ","m","","k","M"};
                const int exponent=field.exponent+st.decade-power;
                int decimals=(field.unit=="Hz" || field.unit=="Sa/s" || field.key=="sweepTime")?6:
                    field.unit=="Cycle" || field.unit=="Ω"?0:field.unit=="%" || power==-9?1:3;
                if (hot) decimals=std::max(decimals,std::min(9,-exponent));
                std::string digits=num(val/std::pow(10.,power),decimals);
                if (st.separator && decimals>3) digits.insert(digits.find('.')+4,st.separator==1?" ":st.comma?".":",");
                auto dot=digits.find('.');
                int cursor=int(dot==std::string::npos?digits.size():dot)-1-exponent+(exponent<0)+(st.separator&&exponent<-3);
                if (st.comma && dot!=std::string::npos) digits[dot]=',';
                std::string displayed=hiz?"HiZ":digits+" "+prefixes[power/3+3]+field.unit;
                if (hot) {
                    if (entering) displayed=st.entry;
                    g.fillRoundRect(f.lcd(x+99,y-10,width+5,20),5*s,F::blue);
                }
                f.txt(x+103,y,displayed,16,F::white,0,width);
                if (hot&&!entering&&!hiz && cursor>=0 && cursor<int(digits.size())) {
                    const float px=std::min(14.08f*s,width*(406.f/480)*s*14.08f*s/std::max(1.f,g.textWidth(displayed,14.08f*s)));
                    const float leftPx=f.lcd(x+103,y).x+g.textWidth(digits.substr(0,cursor),px);
                    auto c=digits.substr(cursor,1);
                    g.fillRect({leftPx,f.lcd(x,y-9).y,g.textWidth(c,px),16*s},F::white);
                    g.text({leftPx,f.lcd(x,y).y},c,px,F::black);
                }
            };
            if (menu==Page::Arb) {
                    for (int i=0;i<21;++i) {
                        const auto cell=f.lcd(210+88*(i%3),40+25*(i/3),88,25);
                        g.strokeRect(cell,s,ink);
                        if (i<8) {
                            if (i==st.selection) g.fillRect(cell,F::white);
                            f.txt(254+88*(i%3),52+25*(i/3),presetNames[i],15,i==st.selection?F::black:F::white,1,84);
                        }
                    }
            } else {
                for(int k=0;k<6;++k) show(base[k],parameter && st.selection==k,240,43+24*k);
                if (arb) {
                    for (int k=0;k<8;++k)
                        if (props["arb"+n]==arbPreset(k)) f.txt(240,163,presetNames[k],15);
                }
                if (clock) f.txt(240,139,"Length              "+std::to_string(sig.points.size())+" pts",14);
                for(int k=0;k<3;++k) show(extra[k],numeric&&!parameter&&!output&&st.selection==k,6,163+24*k);
                show({"Load","load","Ω",sig.load},output,240,187);
                f.txt(240,211,"Output",16);
                f.txt(343,211,sig.enabled?"ON":"OFF",16);
                g.strokeCircle(f.lcd(421,210).center(),6*s,s,rgba(165,165,165));
                f.txt(420,210,"→",14,F::blue,1);
                g.strokeRoundRect(f.lcd(441,201,8,15),3*s,s,F::blue);
                g.fillRect(f.lcd(439,209,12,9),F::blue);
                g.strokeRect(f.lcd(459,201,8,8),s,rgba(150,150,150));
                f.txt(467,215,"×",15,rgba(255,56,54),1);
            }
        }
        auto local=[&](const std::string& text) {
            if (!st.chinese || text.empty()) return text;
            static const std::map<std::string,std::string> captions{
                {"Number","数字"},{"Format","格式"},{"PowerOn","开机上电"},{"Last","上次设置"},{"Set To","设为"},
                {"Default","出厂值"},{"Beeper","蜂鸣器"},{"On","打开"},{"Off","关闭"},{"Page","当前页"},
                {"System","系统"},{"Test/Cal","测试/校准"},{"Output","输出"},{"Setup","设置"},{"Counter","计数器"},
                {"ScrnSvr","屏保"},{"System Info","系统信息"},{"Firmware","固件"},{"Update","升级"},{"Help","帮助"},
                {"UI Style","界面风格"},{"Classical","经典"},{"Up","上移"},{"Down","下移"},{"Select","选择"},
                {"Cancel","取消"},{"Accept","确认"},{"Separator","分隔符"},{"Point","小数点"},{"Space","空格"},
                {"Return","返回"},{"Frequency","频率"},{"Period","周期"},{"Amplitude","幅度"},{"HighLevel","高电平"},
                {"LowLevel","低电平"},{"Offset","偏移"},{"Phase","相位"},{"Harmonic","谐波"},{"DutyCycle","占空比"},
                {"Sine","正弦波"},{"Square","方波"},{"Ramp","斜坡波"},{"Pulse","脉冲波"},{"Noise","噪声"},
                {"DC","直流"},{"Arb","任意波"},{"Arb Type","任意波类型"},{"Arb Mode","任意波模式"},
                {"Type","类型"},{"Source","源"},{"Internal","内部"},{"Load","负载"},{"Polarity","极性"},
                {"Save","保存"},{"Recall","调用"},{"Delete","删除"},{"File Type","文件类型"},{"SelfTest","自检"}
            };
            const auto it=captions.find(text);
            return it==captions.end()?text:it->second;
        };
        for(int k=0;k<6;++k) {
            auto& key=keys[k];
            const auto normal=rgba(142,137,119), pale=rgba(211,207,186);
            const bool split=!key.second.empty();
            const bool action=menu==Page::System ? k==0||k==3 : menu==Page::System2 && k==2;
            g.fillRect(f.lcd(k*80,231,79,41),key.selected&&(!split||action)?F::blue:normal);
            if (split && k!=5 && !action) g.fillRect(f.lcd(k*80,key.lower?252:231,79,20),key.selected?F::blue:pale);
            if (toggle(Page::Waves,Page::Waves2)&&k!=5&&!key.name.empty()) {
                f.txt(40+k*80,241,local(key.name),14,F::black,1,73);
                std::vector<Vec2> icon;
                for (int j=0;j<=30;++j) {
                    double v=0;
                    if (key.name=="Sine") v=std::sin(j*.20943951);
                    if (key.name=="Square") v=j<15?1:-1;
                    if (key.name=="Pulse") v=j<6?1:-1;
                    if (key.name=="Ramp") v=1-std::abs(j-15)/7.5;
                    if (key.name=="Noise") v=std::sin(1.7*j)*std::sin(.8*j);
                    if (key.name=="Arb") v=std::sin(.3*j)*std::exp(-j/26.);
                    icon.push_back(f.lcd(25+k*80+j,260-6*v).center());
                }
                g.polyline(icon,1.35f*s,F::black);
            } else f.txt(40+k*80,split?241:251,local(key.name),15,F::black,1,73);
            if (split) f.txt(40+k*80,262,local(key.second),15,F::black,1,73);
        }
    });
}
