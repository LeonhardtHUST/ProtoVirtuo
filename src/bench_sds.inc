#include <ctime>
#include <bitset>
#include <cstdlib>
#include "sds_decode.h"
// Included by bench_scope.cpp. Landmarks use the 1172 x 781 front photograph
// on the cover of SIGLENT SDS800X HD User Manual EN01A. See docs/SDS824X-HD.md.
namespace {
struct SdsFace : tek::Face {
    static constexpr Color shell=rgba(72,71,73), cap=rgba(65,64,66),
        frame=rgba(30,32,35), trim=rgba(212,213,218), black=rgba(10,10,12),
        blue=rgba(17,141,241), pink=rgba(255,124,172);
    SdsFace(App& app,Rect body) : Face(app.g,app.ui,app.in,body) {
        s=std::min(body.w/938,body.h/486);
        left=body.center().x-582*s;
        top=body.center().y-439*s;
    }
    void body(const Color* colors) {
        for (float x:{188.f,837.f}) {
            slab(x,635,139,46,4,frame);
            slab(x+2,639,133,40,4,cap);
        }
        slab(113,196,937,452,22,rgba(94,92,92));
        slab(116,199,930,446,20,shell);
        slab(122,201,918,434,16,rgba(60,60,63));
        slab(126,204,911,427,13,shell);
        slab(128,205,538,350,10,frame);
        slab(130,208,533,345,9,rgba(13,13,16));
        slab(158,244,482,269,3,black);
        mark(667,205,667,552,1,rgba(125,123,124));
        slab(671,219,61,104,6,frame);
        for (auto x:{671,842,941}) slab(x,325,x==671?168:94,220,6,frame);
        for (int i=0;i<4;++i) {
            float x=682+99*i;
            slab(x-13,549,26,4,2,colors[i]);
            label(x+25,562,std::to_string(i+1),13,trim);
            disc(x-2,586,28,rgba(43,42,44)); disc(x,586,24,frame);
            disc(x,586,18,cap); disc(x,586,16,trim); disc(x,586,14,ink);
            disc(x,586,12,rgba(145,135,125)); disc(x,586,10,trim);
            disc(x,586,6,rgba(241,207,141)); disc(x,586,3,black);
            mark(x-17,586,x-14,586,3,trim); mark(x+14,586,x+17,586,3,trim);
            if (i<2) label(x+27,610,i?"Y":"X",9,trim);
        }
        label(927,621,"All Inputs:  1MΩ / 17pF   400Vpk",7,trim);
        g.fillConvex({pt(920,611),pt(926,600),pt(932,611)},rgba(255,205,60));
        label(926,607,"!",8,black);
        slab(132,559,500,26,2,rgba(84,83,85));
        label(148,572,"SIGLENT",20,trim,0);
        label(318,573,"SDS824X HD",16,trim);
        label(432,567,"200 MHz  2 GSa/s  12-bit",8,trim);
        label(441,578,"Digital Storage Oscilloscope",8,trim);
        label(570,569,"S P O",15,trim);
        label(569,579,"Super Phosphor Oscilloscope",6,trim);
        slab(268,594,164,43,4,frame);
        slab(282,603,44,17,2,trim); slab(284,605,40,13,2,black);
        slab(287,606,34,4,1,rgba(170,164,162));
        slab(350,598,72,35,3,black);
        g.strokeRoundRect(rect(365,605,44,13),5*s,1.2f*s,cap);
        slab(539,595,82,32,3,frame);
        for (int x:{566,594}) { slab(x-9,605,18,12,2,black); mark(x-6,613,x+6,613,3,trim); }
        label(702,256,"Intensity",8,trim);
        mark(682,261,721,261,1,trim);
        label(702,266,"Adjust",8,trim);
        label(702,314,"⇩ Select",8,trim);
        label(756,332,"Vertical",11,trim);
        label(891,332,"Horizontal",11,trim);
        label(985,332,"Trigger",11,trim);
        for (int x : {793,892}) {
            label(x,345,x==793?"V    ◀ ─── ▶    mV":"s     ◀ ─── ▶     ns",7,trim);
            label(x,406,x==793?"⇩ Variable":"⇩ Zoom",8,trim);
            label(x,475,x==793?"Position":"◀ Position ▶",8,trim);
            label(x,531,"⇩ Zero",8,trim);
        }
        label(989,475,"Level",8,trim);
        label(989,531,"⇩ 50%",8,trim);
        for (int x:{767,963}) { label(x,489,"▲",7,trim); label(x,511,"▼",7,trim); }
    }
    bool key(float x,float y,float width,float height,const std::string& title,
             Color ring=cap,const std::string& sub="",float radius=5,float size=8) {
        auto box=rect(x-width/2,y-height/2,width,height);
        bool hot=ui.hotRect(box), down=hot && in.down && box.contains(in.pressPos);
        float t=down?1:0;
        slab(x-width/2-2,y-height/2+2,width+4,height+2,radius+1,rgba(12,12,13));
        slab(x-width/2,y-height/2+t,width,height,radius,hot?mixColor(ring,white,.22f):ring);
        auto color=ring==cap || ring==blue || ring==cyan?ring:frame;
        slab(x-width/2+3,y-height/2+2+t,width-6,height-4,std::max(1.f,radius-2),
             mixColor(color,white,down?.03f:hot?.26f:.09f));
        label(x,y+t-(sub.empty()?0:4),title,size,white);
        if (!sub.empty()) label(x,y+t+4,sub,size,white);
        return hot && in.released && box.contains(in.pressPos);
    }
    void dial(float x,float y,float r,double angle,bool active) {
        for (int j=9;j>0;--j) disc(x-.6f*j,y+.65f*j,r+.27f*j,withAlpha(black,21));
        disc(x,y,r+1,frame);
        disc(x,y,r,rgba(104,102,105));
        for (int i=0;i<16;++i) {
            auto a=angle+i*6.283185307/16;
            disc(x+.88f*r*std::sin(a),y+.88f*r*std::cos(a),r*.15,
                 mixColor(cap,trim,.25-.12*std::cos(a)));
        }
        disc(x,y,r*.88,rgba(128,124,126));
        disc(x,y,r*.81,active?rgba(158,151,153):rgba(108,105,108));
        for (int i=0;i<8;++i) disc(x,y+i*r*.024,r*(.75-i*.067),withAlpha(trim,13));
        disc(x+1,y+r*.18,r*.16,withAlpha(trim,73));
    }
};
struct SdsScope {
    App& app;
    int pid;
    Props props;
    static constexpr Color channel[]={rgba(255,238,0),rgba(253,111,170),rgba(79,211,255),rgba(120,241,163)};
    static constexpr Color surface=rgba(26,30,28), grey=rgba(55,57,57), blue=rgba(7,133,228), black=rgba(0,0,0);
    static constexpr int probes[]={1,10,100};
    std::array<int,4> probe{};
    std::array<bool,4> hidden{};
    struct Record { Samples x; std::array<Samples,4> y; double span=0, stamp=-1; };
    Record live,ref;
    std::deque<Record> history;
    int frame=-1, direction=0, active=0, mathA=0, mathB=1, op=0, window=0, measureCh=0, cursorCh=0;
    int cursor=0, drag=-1, lastTick=0, intensity=85, light=100, grid=40, gridType=0;
    int field=-1, selected=-1, choice=-1, scroll=0;
    std::array<double,6> angles{};
    std::array<double,4> cursors{.25,.75,.25,.75};
    double zoomFactor=2, zoomCenter=.5, oldTime=.0002, firstPos=0, firstDelay=0;
    double lastCapture=-1;
    Vec2 origin;
    bool touch=true, power=true, math=false, reference=false, zoom=false, zoomActive=false;
    bool measure=false, showCursors=false, persist=false, xy=false, dots=false, autoPending=false;
    bool floatMenu=false, axes=false, hasMoved=false;
    std::string page, drop, message;
    Strings options;
    std::function<void(int)> choose;
    Uint64 until=0, lastPlay=0;
    int encoder=0;
    bool select=false;
    SdsScope(App& a,int id):app(a),pid(id) { buses[1].position=90; }
    static std::string n(int k) { return std::to_string(k+1); }
    static std::string ch(int k) { return "C"+n(k); }
    std::string prop(const std::string& name,int k) const {
        auto it=props.find(name+n(k));
        return it==props.end()?"":it->second;
    }
    bool on(int k) const { return prop("show",k)!="Off"; }
    double scale(int k) const { return bench::voltsDiv(props,k); }
    double pos(int k) const { return bench::setting(props,"position"+n(k),0,-4,4); }
    double span() const { return 10*bench::timeDiv(props); }
    int trig() const { for (int i=1;i<4;++i) if (props.at("trigger")=="CH"+n(i)) return i; return 0; }
    bool upperActive=true;
    bool twoLevels() const {
        const auto& type=props.at("triggerType");
        return type=="Window" || type=="Slope" || type=="Runt";
    }
    double bound(bool upper) const {
        return bench::setting(props,upper?"upperLevel":"lowerLevel",upper?.5:-.5,-300,300);
    }
    double level() const {
        return twoLevels()?bound(upperActive):bench::setting(props,"level",0,-100,100);
    }
    double midpoint(int k) const {
        if (live.y[k].empty()) return 0;
        auto mm=std::minmax_element(live.y[k].begin(),live.y[k].end());
        return (*mm.first+*mm.second)/2;
    }
    void note(std::string m) { message=std::move(m); until=SDL_GetTicks()+1900; }
    void set(const std::string& name,const std::string& value) {
        if (props[name]==value) return;
        props[name]=value;
        app.setPartProp(pid,name,value);
    }
    void open(std::string title) {
        page=std::move(title);
        options.clear(); drop.clear();
        field=selected=choice=-1; scroll=0;
    }
    void run(Mode mode) {
        frame=-1; direction=0;
        if (!app.simOn && mode!=Mode::Stop) app.toggleSim();
        app.simulator.acquire(pid,mode);
    }
    bool stopped() const { return !app.simOn || app.simulator.acquisition(pid)==Mode::Stop; }
    void activate(int k,bool close) {
        if (on(k) && active==k && close) {
            set("show"+n(k),"Off");
            for (int i=0;i<4;++i) if (on(i)) {active=i;break;}
            open("");
        } else {
            set("show"+n(k),"On");
            hidden[k]=false;
            active=k;
            open(ch(k));
        }
    }
    void reset() {
        app.setPartProps(pid,mergedProps("sds824xhd",{}));
        open(""); history.clear(); ref={};
        probe={}; hidden={};
        active=gridType=op=0;
        decodeOn=false;resultList=true;bus=resultOffset=0;
        buses[0]=Bus{};buses[1]=Bus{};buses[1].position=90;
        math=reference=zoom=zoomActive=showCursors=measure=persist=xy=dots=axes=autoPending=false;
        intensity=85; grid=40; light=100;
        touch=true; floatMenu=false; quickEnabled=quickVisited=false;
        run(Mode::Run);
    }
    static double stepped(double v,int ticks,double lo,double hi,bool fine=false) {
        if (fine) return std::clamp(v*std::pow(10.,-ticks/100.),lo,hi);
        for (int step=0;step<std::abs(ticks);++step) v=scopeStep(v,ticks>0?-1:1,lo,hi);
        return v;
    }
    void turn(int id,int ticks,bool push) {
        int k=active;
        if (id==0) { encoder=ticks; select=push; return; }
        if (!ticks && !push) return;
        if (id==1) {
            if (push) set("fine"+n(k),prop("fine",k)=="Fine"?"Coarse":"Fine");
            if (ticks) set("scale"+n(k),formatSI(stepped(scale(k),ticks,.0005,10,prop("fine",k)=="Fine"),"V"));
        } else if (id==2) {
            if (push) { zoomActive=!zoom || !zoomActive; zoom=true; }
            if (ticks && zoom && zoomActive) zoomFactor=std::clamp(zoomFactor*std::pow(2.,ticks),2.,1024.);
            else if (ticks) set("timeDiv",formatSI(stepped(span()/10,ticks,props["roll"]=="On"?.05:1e-9,1000),"s"));
        } else if (id==3) set("position"+n(k),num(push?0:std::clamp(pos(k)+ticks*.1,-4.,4.),2));
        else if (id==4) {
            if (zoom && zoomActive) zoomCenter=push?.5:std::clamp(zoomCenter+ticks*.05/zoomFactor,0.,1.);
            else set("delay",formatSI(push?0:std::clamp(bench::delay(props)+ticks*.01*span(),-.5*span(),.5*span()),"s"));
        } else if (id==5) {
            if (push && twoLevels()) upperActive=!upperActive;
            else setLevel(push?midpoint(trig()):level()+ticks*.05*scale(trig()));
        }
    }
    void setLevel(double value) {
        double limit=4.5*scale(trig());
        value=std::clamp(value,-limit,limit);
        if (!twoLevels()) set("level",formatSI(value,"V"));
        else if (upperActive ? value>bound(false) : value<bound(true))
            set(upperActive?"upperLevel":"lowerLevel",formatSI(value,"V"));
    }
    void automatic() {
        if (!autoPending || live.x.empty()) return;
        autoPending=false;
        Props next{{"triggerType","Edge"},{"slope","Rising"},{"triggerMode","Auto"},{"roll","Off"}};
        double lowest=0;
        for (int k=0;k<4;++k) {
            if (!on(k) || live.y[k].empty()) continue;
            auto mm=std::minmax_element(live.y[k].begin(),live.y[k].end());
            double vpp=*mm.second-*mm.first;
            if (vpp<1e-5) continue;
            auto div=scopeStep(vpp/6,1,.0005,10);
            next["scale"+n(k)]=formatSI(div,"V");
            next["position"+n(k)]=num(std::clamp(-midpoint(k)/div,-4.,4.),2);
            auto read=app.sim.scopeReadings.find(pid);
            double hz=read!=app.sim.scopeReadings.end()?read->second[k].hz:0;
            if (hz>0 && (!lowest || hz<lowest)) {
                lowest=hz;
                next["trigger"]="CH"+n(k);
                next["level"]=formatSI(midpoint(k),"V");
                next["timeDiv"]=formatSI(scopeStep(.2/hz,1,1e-9,1000),"s");
            }
        }
        app.setPartProps(pid,next);
    }
    tek::Storage images;
    Props setup;
    int imageId=0, saveType=0, quickAction=0;
    bool quickEnabled=false, quickVisited=false;
    void save() {
        if (saveType==1) {setup=props; note("Setup saved"); return;}
        if (saveType==2) {ref=live; note("Waveform saved"); return;}
        images.mounted=true;
        if (!images.image(0)) { note("Storage full"); return; }
        images.pending.back().name="SDS824X_HD_BMP_"+std::to_string(++imageId)+".bmp";
    }
    void clear() {
        history.clear(); direction=0; frame=-1;
        if (!stopped() && props["acquire"]=="Average") run(Mode::Run);
    }
    void play(int d) {
        if (history.empty()) return note("No history");
        run(Mode::Stop);
        direction=d; frame=d>0?0:int(history.size())-1;
        lastPlay=SDL_GetTicks();
        open("NAVIGATE");
    }
    void action(const std::string& name) {
        if (name=="Auto Setup") { run(Mode::Run); autoPending=true; open(""); }
        else if (name=="Default") reset();
        else if (name=="Save") save();
        else if (name=="Clear Sweeps") clear();
        else if (name=="Quick Action") {
            if (!quickVisited) {quickVisited=true;open("QUICK ACTION");}
            else if (quickEnabled) {
                if (quickAction==0) set("trigger","CH"+n((trig()+1)%4));
                else if (quickAction==1) set("slope",props["slope"]=="Rising"?"Falling":"Rising");
                else if (quickAction==2) persist=!persist;
                else action("MEASURE");
            }
        }
        else if (name=="Touch") touch=!touch;
        else if (name=="Run/Stop") run(stopped()?Mode::Run:Mode::Stop);
        else if (name=="Single") run(Mode::Single);
        else if (name=="Auto" || name=="Normal") { set("triggerMode",name);run(Mode::Run); }
        else if (name=="Zoom") { zoomActive=zoom=!zoom; }
        else if (name=="Roll") {
            bool rolled=props["roll"]=="On";
            if (!rolled) oldTime=span()/10;
            app.setPartProps(pid,{{"roll",rolled?"Off":"On"},{"timeDiv",formatSI(rolled?oldTime:std::max(.05,span()/10),"s")}});
        } else if (name=="MEASURE") { measure=!measure; measureCh=active; open(measure?name:""); }
        else if (name=="CURSORS") { showCursors=!showCursors; cursorCh=active; open(showCursors?name:""); }
        else if (name=="MATH") { math=!math; mathA=active; open(math?name:""); }
        else if (name=="REFERENCE") { reference=!reference; open(reference?name:""); }
        else if (name=="DISPLAY" && page==name) persist=!persist;
        else if (name=="DIGITAL") note("Digital probe not connected");
        else if (name=="DECODE") {
            decodeOn=!decodeOn;
            if (!buses[0].enabled && !buses[1].enabled) buses[bus].enabled=true;
            open(decodeOn?"DECODE":"");
        }
        else open(page==name?"":name);
    }
    void controls(SdsFace& f) {
        using F=SdsFace;
        auto& in=f.in;
        f.body(channel);
        if (f.key(197,617,44,22,"",F::trim,"",11)) {
            power=!power;
            run(power?Mode::Run:Mode::Stop);
        }
        f.g.arc(f.pt(197,617),6*f.s,-60,240,1.4f*f.s,power?white:grey);
        f.mark(197,610,197,617,1.6,power?white:grey);
        auto key=[&](float x,float y,float width,const std::string& label,Color ring,
                     const std::string& operation,const std::string& sub="",float h=21,float radius=5) {
            if (f.key(x,y,width,h,label,power?ring:F::cap,sub,radius,label.size()>6?7.3:8) && power)
                action(operation);
        };
        auto led=[](bool lit) {return lit?F::lime:F::trim;};
        key(764,236,39,"Cursors",led(showCursors),"CURSORS");
        key(819,236,39,"Acquire",F::cap,"ACQUIRE");
        key(874,236,39,"Save",F::cap,"Save");
        key(929,236,39,"Clear",F::cap,"Clear Sweeps","Sweeps");
        key(990,235,52,"Run",stopped()?rgba(255,95,80):F::lime,"Run/Stop","Stop",28,9);
        key(764,273,39,"Measure",led(measure),"MEASURE");
        key(819,273,39,"Display",persist?F::lime:F::cap,"DISPLAY","Persist");
        key(874,273,39,"Quick",F::cap,"Quick Action","Action");
        key(929,273,39,"Decode",led(decodeOn),"DECODE");
        key(990,273,52,"Auto",F::blue,"Auto Setup","Setup",28,9);
        key(758,310,38,"Navigate",F::cap,"NAVIGATE","",21,10);
        if (f.key(802,310,30,21,"◀",F::cap,"",10,10) && power) play(-1);
        if (f.key(843,310,30,21,"■",F::cap,"",10,10) && power) direction=0;
        if (f.key(882,310,30,21,"▶",F::cap,"",10,10) && power) play(1);
        key(929,310,39,"Touch",led(touch),"Touch");
        key(988,310,42,"Default",F::cyan,"Default","",22,10);
        for (int i=0;i<4;++i) {
            auto color=power && on(i) && active==i?channel[i]:mixColor(channel[i],F::cap,.54f);
            if (f.key(700,365+37*i,46,29,n(i),color,"",15,13) && power) activate(i,true);
        }
        key(700,513,38,"Digital",F::trim,"DIGITAL");
        key(766,439,38,"Math",led(math),"MATH");
        key(815,439,38,"Ref",led(reference),"REFERENCE");
        key(866,439,38,"Roll",led(props["roll"]=="On"),"Roll");
        key(915,439,38,"",led(zoom),"Zoom");
        f.g.strokeCircle(f.pt(913,437),4.5*f.s,1.6f*f.s,white);
        f.mark(916,441,921,446,1.6,white);
        key(988,359,42,"Setup",F::trim,"TRIGGER");
        key(988,393,42,"Auto",led(props["triggerMode"]=="Auto"),"Auto");
        key(988,427,42,"Normal",led(props["triggerMode"]=="Normal"),"Normal");
        key(988,460,42,"Single",led(app.simulator.acquisition(pid)==Mode::Single),"Single");
        static const float dials[][3]={{701,289,18},{793,371,25},{892,371,25},{793,500,18},{892,500,18},{992,500,18}};
        static const char* hints[]={"Intensity / Select","V/div / Variable","Time/div / Zoom","Position / Zero","Delay / Zero","Level / 50%"};
        encoder=0; select=false;
        for (int i=0;i<6;++i) {
            float x=dials[i][0],y=dials[i][1],r=dials[i][2];
            auto hit=f.rect(x-r,y-r,r*2,r*2);
            bool hot=power && f.ui.hotRect(hit);
            if (hot) f.ui.tooltip(hit,hints[i]);
            if (hot && in.pressed) { drag=i; origin=in.mouse; lastTick=0; hasMoved=false; }
            int ticks=0;
            bool push=false;
            if (drag==i) {
                int step=int((origin.y-in.mouse.y)/std::max(3.f,3*f.s));
                ticks=step-lastTick;
                lastTick=step;
                if (step) hasMoved=true;
                if (!in.down) { push=hot && in.released && !hasMoved; drag=-1; }
            } else if (hot) ticks=f.ui.wheelSteps("sds.knob."+n(i),hit);
            turn(i,ticks,push);
            angles[i]+=ticks*.19635;
            f.dial(x,y,r,angles[i],hot || drag==i);
        }
        f.disc(701,242,7,power && (field>=0 || showCursors || !options.empty())?F::lime:grey);
        f.label(701,242,"↻",10,F::trim);
    }
    struct LCD {
        SdsFace& f;
        SdsScope& scope;
        float s;
        LCD(SdsFace& face,SdsScope& self): f(face),scope(self),s(face.s*476/1024) {}
        Rect rect(float x,float y,float w,float h) const {return f.rect(161+x*476/1024,247+y*263/600,w*476/1024,h*263/600);}
        void fill(float x,float y,float w,float h,Color c) { f.g.fillRect(rect(x,y,w,h),c); }
        void text(float x,float y,const std::string& str,float size=19,Color c=white,int align=0,float limit=0) {
            auto p=rect(x,y,0,0);
            float px=size*s;
            if (limit && f.g.textWidth(str,px)>limit*s) px*=limit*s/f.g.textWidth(str,px);
            f.g.text({p.x,p.y},str,px,c,align);
        }
        bool hit(float x,float y,float w,float h) {
            auto r=rect(x,y,w,h);
            return scope.touch && f.ui.hotRect(r) && f.in.released && r.contains(f.in.pressPos) && scope.drag==-1;
        }
        int wheel(float x,float y,float w,float h) {
            auto r=rect(x,y,w,h);
            return scope.touch && f.ui.hotRect(r)?f.ui.wheelSteps("sds.lcd",r):0;
        }
    };
    bool quick() const { return page=="Channel" || page=="Timebase" || page=="Add"; }
    bool side() const { return !page.empty() && !quick(); }
    void menu(LCD& d) {
        if (page.empty()) return;
        const bool popup=quick();
        float left=popup?(page=="Timebase"?610:std::min(556,active*131)):824;
        float top=popup?128:44;
        float width=popup?250:200;
        float height=536-top;
        d.fill(left,top,width,height,surface);
        d.fill(left,top,width,2,grey);
        if (!popup) {
            d.text(915,22,page,19,white,1,138);
            d.text(1005,22,"×",24);
            if (options.empty() && d.hit(824,0,200,44)) {open("");return;}
        }
        bool modal=!options.empty();
        if (modal) {
            float h=48*options.size(), y=std::min(top+selected*77-scroll,536-h);
            choice=std::clamp(choice+encoder-d.wheel(left,y,width,h),0,int(options.size())-1);
            d.fill(left,y,width,h,grey);
            for (int i=0;i<int(options.size());++i) {
                if (choice==i) d.fill(left,y+48*i,width,48,blue);
                d.text(left+12,y+48*i+24,options[i],19,white,0,width-20);
                if (d.hit(left,y+48*i,width,48)) { choice=i; select=true; }
            }
            if (select) { auto fn=choose; options.clear(); fn(choice); }
            else if (d.hit(0,0,1024,600)) options.clear();
            encoder=0; select=false;
            return;
        }
        int index=0, step=popup?66:77;
        auto& g=d.f.g;
        g.pushClip(d.rect(left,top,width,height));
        auto row=[&](const std::string& title,const std::string& value,bool list=false) {
            float y=top+step*index-scroll;
            ++index;
            if (y+step<top || y>=536) return false;
            d.text(left+9,y+18,title,18,white,0,width-16);
            d.fill(left+7,y+33,width-14,step-38,field==index-1?blue:black);
            d.text(left+15,y+14+step/2,value,19,white,0,width-42);
            if (list) d.text(left+width-25,y+14+step/2,"⌄",19,trimColor());
            return d.hit(left,std::max(y,top),width,std::min(y+step,536.f)-std::max(y,top));
        };
        auto list=[&](const std::string& title,const Strings& values,int current,std::function<void(int)> fn) {
            if (row(title,values[current],true)) {
                selected=index-1;
                field=-1;
                options=values; choice=current; choose=std::move(fn);
            }
        };
        auto property=[&](std::string title,std::string name,Strings values) {
            int i=std::find(values.begin(),values.end(),props[name])-values.begin();
            list(title,values,i==int(values.size())?0:i,[this,name,values](int j){set(name,values[j]);});
        };
        auto flag=[&](const char* label,bool& enabled) { if (row(label,enabled?"On":"Off")) enabled=!enabled; };
        auto adjust=[&](const std::string& title,const std::string& value) {
            if (row(title,value)) field=field==index-1?-1:index-1;
            if (field!=index-1) return 0;
            if (select) field=-1;
            int ticks=encoder;
            encoder=0;select=false;
            return ticks;
        };
        auto source=[&](const std::string& title,int& id) {list(title,{"C1","C2","C3","C4"},id,[&id](int i){id=i;});};
        auto dial=[&](int id,const std::string& title,const std::string& val) { turn(id,adjust(title,val),false); };
        auto chId=n(active);
        if (page=="Channel") {
            dial(1,ch(active)+"   Scale",formatSI(scale(active)*probes[probe[active]],"V/div"));
            property("Coarse / Fine","fine"+chId,{"Coarse","Fine"});
            dial(3,"Offset",formatSI(pos(active)*scale(active),"V"));
            if (row("Set to zero","0 V")) turn(3,0,true);
            if (row("Menu",ch(active))) open(ch(active));
            if (row("Channel","Close")) activate(active,true);
        } else if (page=="Timebase") {
            dial(2,"Timebase",formatSI(span()/10,"s/div"));
            dial(4,"Delay",formatSI(bench::delay(props),"s"));
            if (row("Set to zero","0 s")) turn(4,0,true);
            if (row("Trigger Position","Left")) set("delay",formatSI(.5*span(),"s"));
            if (row("Trigger Position","Right")) set("delay",formatSI(-.5*span(),"s"));
            if (row("Acquire","Menu")) open("ACQUIRE");
        } else if (page=="Add") {
            for (int i=0;i<4;++i) if (row(ch(i),on(i)?"On":"Off")) activate(i,false);
            if (row("Math","F1")) action("MATH");
            if (row("Reference","Ref")) action("REFERENCE");
        } else if (page==ch(active)) {
            if (row("Channel",on(active)?"On":"Off")) activate(active,true);
            property("Coupling","couple"+chId,{"DC","AC","GND"});
            property("BW Limit","bw"+chId,{"Full","20MHz"});
            list("Probe",{"1X","10X","100X"},probe[active],[this](int i){probe[active]=i;});
            list("Apply to",{"Trigger","FFT","Simple Measure","Cursor"},0,[this](int i){
                if (!i) {set("trigger","CH"+n(active));open("TRIGGER");}
                if (i==1) {math=true;mathA=active;op=3;open("MATH");}
                if (i==2) {measure=true;measureCh=active;open("MEASURE");}
                if (i==3) {showCursors=true;cursorCh=active;open("CURSORS");}
            });
            property("Invert","invert"+chId,{"Off","On"});
            flag("Hide",hidden[active]);
        } else if (page=="TRIGGER") {
            property("Type","triggerType",{"Edge","Slope","Pulse","Window","Interval","Dropout","Runt","Nth Edge"});
            property("Source","trigger",{"CH1","CH2","CH3","CH4","Free"});
            const auto type=props["triggerType"];
            if (type!="Window") property("Slope","slope",{"Rising","Falling"});
            if (twoLevels()) {
                for (bool upper:{true,false}) {
                    if (row(upper?"Upper Level":"Lower Level",formatSI(bound(upper),"V"))) {
                        field=index-1;
                        upperActive=upper;
                    }
                    if (field==index-1 && encoder) {
                        upperActive=upper;
                        turn(5,encoder,false);
                        encoder=0;
                    }
                }
            } else dial(5,"Level",formatSI(level(),"V"));
            auto duration=[&](const char* title,const char* key,double seconds) {
                if (int t=adjust(title,formatSI(seconds,"s")))
                    set(key,formatSI(stepped(seconds,-t,33e-9,10,true),"s"));
            };
            if (type=="Pulse") {
                property("Limit","pulseWhen",{"=","!=","<",">"});
                duration("Width","pulseWidth",bench::pulseWidth(props));
            } else if (type=="Slope" || type=="Interval") {
                property("Limit","timeLimit",{"<=",">=","Inside","Outside"});
                bool range=props["timeLimit"]=="Inside" || props["timeLimit"]=="Outside";
                duration(range?"Lower Time":"Time","pulseWidth",bench::pulseWidth(props));
                if (range) duration("Upper Time","upperTime",bench::setting(props,"upperTime",.002,33e-9,10));
            } else if (type=="Dropout") {
                property("Dropout","dropout",{"Edge","State"});
                duration("Time","pulseWidth",bench::pulseWidth(props));
            } else if (type=="Nth Edge") {
                duration("Idle Time","pulseWidth",bench::pulseWidth(props));
                int count=int(bench::setting(props,"edgeNumber",3,1,65535));
                if (int t=adjust("Edge Number",std::to_string(count)))
                    set("edgeNumber",std::to_string(std::clamp(count+t,1,65535)));
            }
            property("Coupling","triggerCoupling",{"DC","AC","Noise Reject","HF Reject","LF Reject"});
            double hold=bench::setting(props,"holdoff",8e-9,8e-9,30);
            if (int t=adjust("Holdoff",formatSI(hold,"s")))
                set("holdoff",formatSI(std::clamp(hold+t*8e-9,8e-9,30.),"s"));
            property("Mode","triggerMode",{"Auto","Normal"});
        } else if (page=="ACQUIRE") {
            list("Interpolation",{"Sin(x)/x","Linear","Dots"},dots?2:1,[this](int i){
                if (!i) note("Sin(x)/x unavailable");
                else dots=i==2;
            });
            property("Memory Depth","memoryDepth",{"10k","100k"});
            property("Acquisition","acquire",{"Sample","Peak Detect","Average"});
            if (props["acquire"]=="Average") property("Averages","averages",{"4","16","64","128"});
            flag("XY",xy);
            if (row("Roll",props["roll"])) action("Roll");
            if (row("Auto Setup","Run")) action("Auto Setup");
        } else if (page=="DISPLAY") {
            list("Menu Style",{"Embedded","Floating"},floatMenu,[this](int i){floatMenu=i;});
            list("Grid",{"Full Grid","Cross Hair","Off"},gridType,[this](int i){gridType=i;});
            auto percent=[&](const char* label,int& v,int lo) {
                v=std::clamp(v+adjust(label,std::to_string(v)+"%"),lo,100);
            };
            percent("Intensity",intensity,0);percent("LCD Brightness",light,10);percent("Graticule",grid,0);
            flag("Axis Label Setting",axes);
            flag("Persist",persist);
        } else if (page=="MATH") {
            flag("F1",math);
            list("Operator",{"+","-","×","FFT"},op,[this](int i){op=i;});
            source("Source A",mathA);
            if (op==3) list("Window",{"Hanning","Flattop","Rectangular"},window,[this](int i){window=i;});
            else source("Source B",mathB);
        } else if (page=="DECODE") {
            auto& b=buses[bus];
            if (row("Result List",resultList?"On":"Off")) open("RESULT LIST");
            list("Bus",{"Bus1","Bus2"},bus,[this](int i){bus=i;resultOffset=0;});
            flag("Bus Operation",b.enabled);
            if (row("Bus Display",formats[b.format])) open("BUS DISPLAY");
            list("Bus Protocol",{"I2C","UART"},b.cfg.protocol=="UART",[this](int i){
                auto& cfg=buses[bus].cfg;
                cfg.protocol=i?"UART":"I2C";
                if (!i && cfg.second<0) cfg.second=(cfg.source+1)%4;
                resultOffset=0;
            });
            if (row("Protocol Signals","Signal")) open("SIGNAL");
            if (row("Protocol Config",b.cfg.protocol)) open(b.cfg.protocol+" CONFIG");
            if (row("Protocol Copy","Copy")) note("Serial trigger unavailable");
        } else if (page=="SIGNAL") {
            auto& cfg=buses[bus].cfg;
            bool uart=cfg.protocol=="UART";
            source(uart?"RX":"SCL",cfg.source);
            auto threshold=[&](double& v){v=std::clamp(v+.05*adjust("Threshold",formatSI(v,"V")),-50.,50.);};
            threshold(cfg.threshold);
            if (uart) list("TX",{"Off","C1","C2","C3","C4"},cfg.second+1,[this](int i){buses[bus].cfg.second=i-1;});
            else source("SDA",cfg.second);
            if (cfg.second>=0) threshold(cfg.threshold2);
            if (row("Return","DECODE")) open("DECODE");
        } else if (page=="BUS DISPLAY") {
            auto& b=buses[bus];
            list("Format",formats,b.format,[this](int i){buses[bus].format=i;});
            b.position=std::clamp(b.position+adjust("Position",std::to_string(b.position)+"%"),0,100);
            if (row("Return","DECODE")) open("DECODE");
        } else if (page=="RESULT LIST") {
            flag("List",resultList);
            resultOffset=std::max(0,resultOffset+adjust("Line",std::to_string(resultOffset+1)));
            if (row("Return","DECODE")) open("DECODE");
        } else if (page=="I2C CONFIG") {
            flag("Include R/W Bit",buses[bus].cfg.includeRW);
            if (row("Return","DECODE")) open("DECODE");
        } else if (page=="UART CONFIG") {
            auto& b=buses[bus];
            auto& cfg=b.cfg;
            static const Strings rates={"600","1200","2400","4800","9600","19200","38400","57600","115200","Custom"};
            static const Strings parity={"None","Odd","Even","Mark","Space"};
            list("Baud",rates,b.rate,[this](int i){
                auto& b=buses[bus];
                b.rate=i;
                if (i!=9) b.cfg.baud=std::atoi(rates[i].c_str());
            });
            if (b.rate==9) cfg.baud=std::clamp(cfg.baud+adjust("Custom",std::to_string(cfg.baud)),1,10000000);
            list("Data Length",{"5","6","7","8"},cfg.bits-5,[this](int i){buses[bus].cfg.bits=i+5;});
            list("Parity Check",parity,int(std::find(parity.begin(),parity.end(),cfg.parity)-parity.begin()),
                 [this](int i){buses[bus].cfg.parity=parity[i];});
            list("Stop Bit",{"1","1.5","2"},int(2*cfg.stop-2),[this](int i){buses[bus].cfg.stop=1+i*.5;});
            list("Idle Level",{"Low","High"},cfg.idleHigh,[this](int i){buses[bus].cfg.idleHigh=i;});
            list("Bit Order",{"LSB","MSB"},cfg.msb,[this](int i){buses[bus].cfg.msb=i;});
            if (row("Return","DECODE")) open("DECODE");
        } else if (page=="MEASURE") {
            flag("Measure",measure);source("Source",measureCh);
            if (row("Clear Sweeps","Clear")) clear();
        } else if (page=="CURSORS") {
            flag("Cursors",showCursors);source("Source",cursorCh);
            list("Cursor",{"X1","X2","Y1","Y2"},cursor,[this](int i){cursor=i;});
            if (row("Reset","Default")) cursors={.25,.75,.25,.75};
        } else if (page=="REFERENCE") {
            flag("Ref",reference);
            source("Source",refCh);
            if (row("Save","Ref")) { ref=live; reference=true; }
            if (row("Clear","Ref")) {ref={};reference=false;}
        } else if (page=="NAVIGATE") {
            int count=int(history.size());
            if (int t=adjust("Frame",std::to_string(frame<0?count:frame+1)+" / "+std::to_string(count));t && count) {
                int current=frame<0?count-1:frame;
                run(Mode::Stop); frame=std::clamp(current+t,0,count-1);
            }
            if (row("Play","Forward")) play(1);
            if (row("Play","Backward")) play(-1);
            if (row("Stop","Stop")) direction=0;
            if (row("History","Exit")) { run(Mode::Run); open(""); }
        } else if (page=="UTILITY") {
            list("Save Button",{"Screenshot","Setup","Waveform"},saveType,[this](int i){saveType=i;});
            if (row("Save","Save")) save();
            if (row("Recall","Setup")) { if (!setup.empty()) app.setPartProps(pid,setup); else note("No setup"); }
            if (row("Recall","Waveform")) { if (!ref.x.empty()) reference=true; else note("No waveform"); }
            if (row("Quick Action","Menu")) {quickVisited=true;open("QUICK ACTION");}
            if (row("Default","Default")) reset();
        } else if (page=="QUICK ACTION") {
            flag("Quick Action",quickEnabled);
            list("Action",{"Trigger Source","Slope","Persist","Measure"},quickAction,[this](int i){quickAction=i;});
        }
        int maxScroll=std::max(0,int(index*step-height));
        scroll=std::clamp(scroll-d.wheel(left,top,width,height)*40,0,maxScroll);
        if (maxScroll) d.fill(left+width-5,top+height*scroll/(height+maxScroll),4,height*height/(height+maxScroll),blue);
        g.popClip();
    }
    int refCh=0;
    static Color trimColor() {return SdsFace::trim;}
    void acquire() {
        auto& sim=app.sim;
        auto xi=sim.scopeX.find(pid);
        auto yi=sim.scope.find(pid);
        if (app.simOn && xi!=sim.scopeX.end() && yi!=sim.scope.end()) {
            live={xi->second,yi->second,span(),sim.time};
            if (!stopped() && !live.x.empty() && sim.time!=lastCapture) {
                if (sim.time<lastCapture || (!history.empty() && history.back().span!=live.span)) clearHistory();
                // Keep deep records bounded even when several windows are open.
                const size_t maxFrames=std::min<size_t>(64,1000000/live.x.size());
                while (history.size()>=std::max<size_t>(1,maxFrames)) history.pop_front();
                history.push_back(live);
                lastCapture=sim.time;
            }
        } else live={};
        if (direction && SDL_GetTicks()>=lastPlay+100) {
            int next=frame+direction;
            if (next>=0 && next<int(history.size())) frame=next;
            else direction=0;
            lastPlay=SDL_GetTicks();
        }
        if (frame>=0 && frame<int(history.size())) live=history[frame];
        automatic();
    }
    void clearHistory() { history.clear(); frame=-1; direction=0; }
    void gestures(LCD& d,Rect box,bool zoomed) {
        auto& in=d.f.in;
        bool hot=touch && d.f.ui.hotRect(box);
        if (hot && in.pressed && drag<0) {
            origin=in.mouse;
            zoomActive=zoomed;
            drag=6;
            firstPos=pos(active); firstDelay=bench::delay(props);
            if (showCursors) for (int i=0;i<4;++i) {
                float dist=i<2?std::abs(in.mouse.x-box.x-box.w*cursors[i]):std::abs(in.mouse.y-box.y-box.h*cursors[i]);
                if (dist<9*d.s) { drag=7+i; cursor=i;break; }
            }
            if (in.mouse.x>box.r()-18*d.s) {
                drag=11;
                if (twoLevels()) {
                    double v=((box.center().y-in.mouse.y)/box.h*8-pos(trig()))*scale(trig());
                    upperActive=std::abs(bound(true)-v)<=std::abs(bound(false)-v);
                }
            }
        }
        if (hot && drag<0) {
            int ticks=d.f.ui.wheelSteps("sds.trace",box);
            if (ticks) {zoomActive=zoomed; turn(2,ticks,false);}
        }
        if (drag<6 || zoomActive!=zoomed) return;
        Vec2 delta=in.mouse-origin;
        if (drag>=7 && drag<11)
            cursors[drag-7]=std::clamp(drag<9?(in.mouse.x-box.x)/box.w:(in.mouse.y-box.y)/box.h,0.f,1.f);
        else if (drag==11) setLevel(((box.center().y-in.mouse.y)/box.h*8-pos(trig()))*scale(trig()));
        else if (len(delta)>3) {
            std::string key,value;
            if (std::abs(delta.y)>std::abs(delta.x)) {
                key="position"+n(active); value=num(std::clamp(firstPos-8*delta.y/box.h,-4.,4.),2);
            } else if (zoomed) {
                zoomCenter=std::clamp(zoomCenter-delta.x/box.w/zoomFactor,0.,1.);
                origin=in.mouse;
            } else {
                key="delay"; value=formatSI(std::clamp(firstDelay-span()*delta.x/box.w,-.5*span(),.5*span()),"s");
            }
            if (!key.empty()) {
                if (in.released) set(key,value);
                else props[key]=value;
            }
        } else if (in.released && side()) open("");
        if (!in.down) drag=-1;
    }
    void plot(LCD& d,Rect box,bool zoomed,bool allow) {
        auto& g=d.f.g;
        if (allow) gestures(d,box,zoomed);
        float s=d.s;
        g.pushClip(box);
        float mid=box.center().y;
        double magnify=zoomed?zoomFactor:1,center=zoomed?zoomCenter:.5;
        auto X=[&](double x) { return float(box.center().x+(x-center)*box.w*magnify); };
        auto Y=[&](double v,int k) {return float(mid-(pos(k)+v/scale(k))*box.h/8);};
        if (gridType!=2) for (int i=0;i<=10;++i) {
            float x=box.x+i*box.w/10,y=box.y+i*box.h/8;
            auto line=[&](Vec2 a,Vec2 b,bool centerLine) {
                Color col=withAlpha(white,grid*(centerLine?1.7:.8));
                if (centerLine) g.line(a,b,std::max(1.f,s),col);
                else if (!gridType) g.dashedLine(a,b,std::max(.7f,s),1.2f*s,4*s,col);
            };
            line({x,box.y},{x,box.b()},i==5);
            if (i<9) line({box.x,y},{box.r(),y},i==4);
        }
        if (zoom && !zoomed) {
            float a=X(zoomCenter-.5/zoomFactor), b=X(zoomCenter+.5/zoomFactor);
            g.fillRect({a,box.y,b-a,box.h},withAlpha(blue,65));
        }
        auto trace=[&](const Samples& xs,const Samples& ys,int k,Color c,bool fft=false) {
            if (xs.size()!=ys.size() || xs.empty()) return;
            std::vector<Vec2> points;
            auto flush=[&] {
                if (xy) g.polyline(points,std::max(1.f,1.55f*s),c);
                else bench::plotTrace(g,points,std::max(1.35f,1.7f*s),c);
                points.clear();
            };
            double div=scale(k),offset=pos(k);
            for (size_t i=0;i<xs.size();++i) {
                if (!xy && i && xs[i]<xs[i-1]) flush();
                float x=X(xs[i]), y=fft?float(mid-(ys[i]+30)*box.h/80):float(mid-(offset+ys[i]/div)*box.h/8);
                if (!std::isfinite(x) || !std::isfinite(y)) {flush();continue;}
                if (dots) { if (box.contains({x,y})) g.fillCircle({x,y},std::max(1.f,s),c); }
                else points.emplace_back(x,y);
            }
            flush();
        };
        if (xy) {
            Samples x=live.y[0];
            for (auto& v:x) v=.5+(v/scale(0)+pos(0))/10;
            trace(x,live.y[1],1,channel[1]);
        } else for (int i=0;i<4;++i) if (on(i) && !hidden[i]) {
            if (persist) for (int j=2;j<=std::min<int>(history.size(),9);++j) {
                auto& old=history[history.size()-j];
                trace(old.x,old.y[i],i,withAlpha(channel[i],120/j));
            }
            trace(live.x,live.y[i],i,withAlpha(channel[i],255*intensity/100));
            float y=std::clamp(Y(0,i),box.y+8*s,box.b()-8*s);
            g.fillRect({box.x,y-8*s,21*s,16*s},channel[i]);
            g.text({box.x+10*s,y},ch(i),14*s,black,1);
        }
        if (reference) trace(ref.x,ref.y[refCh],refCh,white);
        if (math && !live.y[mathA].empty()) {
            if (op==3) {
                static const char* windows[]={"Hanning","Flattop","Rectangular"};
                auto fft=bench::spectrum(live.x,live.y[mathA],span(),windows[window]);
                Samples bins(fft.db.size());
                if (bins.size()>1) {
                    for (size_t i=0;i<bins.size();++i) bins[i]=float(i)/(bins.size()-1);
                    trace(bins,fft.db,mathA,blue,true);
                    g.text({box.x+15*s,box.y+30*s},"FFT   "+formatSI(fft.peak*fft.binHz,"Hz"),18*s,white);
                }
            } else if (live.y[mathA].size()==live.y[mathB].size()) {
                Samples v=live.y[mathA];
                for (size_t i=0;i<v.size();++i) {
                    float b=live.y[mathB][i];
                    v[i]=op==0?v[i]+b:op==1?v[i]-b:v[i]*b;
                }
                trace(live.x,v,mathA,blue);
            }
        }
        if (props["trigger"]!="Free") {
            float tx=X(.5-bench::delay(props)/span());
            if (twoLevels()) {
                float other=std::clamp(Y(bound(!upperActive),trig()),box.y+8*s,box.b()-8*s);
                g.strokeCircle({box.r()-5*s,other},5*s,2*s,channel[trig()]);
            }
            float ty=std::clamp(Y(level(),trig()),box.y+8*s,box.b()-8*s);
            g.fillConvex({{tx-10*s,box.y},{tx+10*s,box.y},{tx,box.y+11*s}},blue);
            g.fillConvex({{box.r(),ty-9*s},{box.r(),ty+9*s},{box.r()-10*s,ty}},channel[trig()]);
        }
        if (axes) for (int j=-3;j<=3;++j)
            g.text({box.x+24*s,mid-j*box.h/8},formatSI((j-pos(active))*scale(active),"V"),15*s,channel[active]);
        if (showCursors && (!zoom || zoomed)) {
            for (int i=0;i<4;++i) {
                float x=box.x+box.w*cursors[i],y=box.y+box.h*cursors[i];
                Vec2 a=i<2?Vec2{x,box.y}:Vec2{box.x,y},b=i<2?Vec2{x,box.b()}:Vec2{box.r(),y};
                g.dashedLine(a,b,std::max(1.f,s),5*s,3*s,cursor==i?yellow:white);
            }
            double dt=span()*(cursors[1]-cursors[0])/magnify;
            double dv=(cursors[2]-cursors[3])*8*scale(cursorCh)*probes[probe[cursorCh]];
            g.text({box.x+24*s,box.y+17*s},"ΔX "+formatSI(dt,"s")+"   ΔY "+formatSI(dv,"V")+
                   (dt?"   1/ΔX "+formatSI(std::abs(1/dt),"Hz"):""),18*s,white);
        }
        if (zoom) g.strokeRect(box,1.5f*s,zoomActive==zoomed?blue:grey);
        g.popClip();
    }
    void descriptors(LCD& d) {
        int col=0;
        for (int k=0;k<4;++k) {
            if (!on(k)) continue;
            float x=2+col++*129;
            d.fill(x,536,127,62,active==k?blue:grey);
            d.fill(x+2,538,123,58,grey);d.fill(x+2,538,123,18,black);
            d.text(x+6,547,ch(k),18,channel[k]);
            d.text(x+121,547,prop("couple",k)+"1M",17,channel[k],2,75);
            int gain=probes[probe[k]];
            d.text(x+5,567,std::to_string(gain)+"X",16);
            d.text(x+121,567,formatSI(scale(k)*gain,"V"),17,white,2,77);
            d.text(x+5,586,prop("bw",k)=="Full"?"FULL":"20M",16);
            d.text(x+121,586,formatSI(pos(k)*scale(k)*gain,"V"),16,white,2,76);
            if (d.hit(x,536,127,62)) {active=k;open("Channel");}
            int ticks=d.wheel(x,536,127,62);
            if (ticks) {active=k;turn(1,ticks,false);}
        }
        float add=2+col*129;
        d.fill(add,536,123,62,rgba(20,20,20));d.text(add+62,566,"+",40,trimColor(),1);
        if (d.hit(add,536,123,62)) open("Add");
        d.fill(646,536,155,62,grey);
        d.text(651,547,"Timebase",17);
        d.text(651,566,formatSI(bench::delay(props),"s"),16,white,0,63);
        d.text(796,566,formatSI(span()/10,"s/div"),16,white,2,80);
        d.text(651,586,formatSI(live.x.size(),"pts"),16,white,0,65);
        if (live.x.size()>1) d.text(796,586,formatSI((live.x.size()-1)/span(),"Sa/s"),16,white,2,80);
        if (d.hit(646,536,155,62)) open("Timebase");
        turn(2,d.wheel(646,536,155,62),false);
        d.fill(803,536,142,62,grey);
        d.text(807,547,"Trigger",17,yellow);
        d.text(941,547,props["trigger"]=="Free"?"Free":ch(trig())+" "+props["triggerCoupling"],16,channel[trig()],2,75);
        d.text(807,566,props["triggerMode"],16);
        d.text(941,566,formatSI(level(),"V"),16,white,2,73);
        d.text(807,586,props["triggerType"],16);
        d.text(941,586,props["triggerType"]=="Window"?(upperActive?"Upper":"Lower"):props["slope"],16,white,2);
        if (d.hit(803,536,143,62)) open("TRIGGER");
        turn(5,d.wheel(803,536,143,62),false);
        auto now=std::time(nullptr);
        std::tm* time=std::localtime(&now);
        if (time) {
            char stamp[32];
            std::strftime(stamp,sizeof stamp,"%H:%M:%S",time);
            d.text(1021,567,stamp,15,white,2,72);
            std::strftime(stamp,sizeof stamp,"%Y/%m/%d",time);
            d.text(1021,586,stamp,14,white,2,72);
        }
    }
    void toolbar(LCD& d) {
        static const char* labels[]={"Utility","Display","Acquire","Trigger","Cursors","Meas","Analysis"};
        static const char* pages[]={"UTILITY","DISPLAY","ACQUIRE","TRIGGER","CURSORS","MEASURE","MATH"};
        static const Strings links[]={{"Menu","Save/Recall","Default"},{"Menu","Persist"},{"Menu","Auto Setup","Roll","Zoom"},
            {"Menu","Auto","Normal","Single"},{"Menu"},{"Menu"},{"Math","FFT","Reference","Navigate","Decode"}};
        d.fill(0,0,1024,44,surface);
        for (int i=0;i<7;++i) {
            float x=98*i;
            if (drop==labels[i]) d.fill(x,0,98,44,grey);
            d.text(x+49,22,labels[i],19,white,1,90);
            d.fill(x+97,0,1,44,grey);
            if (d.hit(x,0,98,44)) {
                if (drop==labels[i]) drop.clear();
                else {open("");drop=labels[i];}
            }
        }
        d.text(690,12,"SIGLENT",14);
        auto status=app.sim.scopeStatus.find(pid);
        const char* state=stopped()?"Stop":status==app.sim.scopeStatus.end()?"Ready":triggerName(status->second.trigger);
        d.text(816,12,state,15,stopped()?red:cyan,2,60);
        auto readings=app.sim.scopeReadings.find(pid);
        double hz=readings==app.sim.scopeReadings.end()?0:readings->second[trig()].hz;
        d.text(690,32,hz>0?"f="+formatSI(hz,"Hz"):"f= --",15,yellow,0,128);
        for (int i=0;i<7;++i) if (drop==labels[i]) {
            int j=0;
            for (auto& link:links[i]) {
                float x=98*i,y=44+48*j++;
                d.fill(x,y,212,47,grey);
                d.text(x+13,y+24,link,19);
                if (!d.hit(x,y,212,47)) continue;
                drop.clear();
                if (link=="Menu" || link=="Save/Recall") {
                    if (i==4) {showCursors=true;cursorCh=active;}
                    if (i==5) {measure=true;measureCh=active;}
                    open(pages[i]);
                } else if (link=="Persist") persist=!persist;
                else if (link=="Math" || link=="FFT") {math=true;mathA=active;op=link=="FFT"?3:0;open("MATH");}
                else if (link=="Reference") {reference=true;open("REFERENCE");}
                else if (link=="Navigate") open("NAVIGATE");
                else if (link=="Decode") {if (decodeOn) open("DECODE"); else action("DECODE");}
                else action(link);
                return;
            }
            if (d.hit(0,44,1024,556)) drop.clear();
        }
    }
    struct Bus {
        sds::Decode cfg;
        bool enabled=false;
        int format=2, position=100, rate=4;
        std::vector<sds::Frame> frames;
    };
    Bus buses[2];
    const Strings formats{"Binary","Decimal","Hex","ASCII"};
    bool decodeOn=false, resultList=true;
    int bus=0, resultOffset=0;
    static std::string number(int value,int format) {
        if (format==0) return std::bitset<16>(value).to_string().substr(value>255?5:8);
        if (format==1) return std::to_string(value);
        if (format==3 && value>=32 && value<127) return std::string(1,char(value));
        char buf[16];std::snprintf(buf,sizeof buf,"0x%02X",value);
        return buf;
    }
    void decodeScreen(LCD& d,float width,float height) {
        auto& g=d.f.g;
        g.pushClip(d.rect(0,44,width,height));
        for (int i=0;i<2;++i) {
            auto& b=buses[i];
            b.frames.clear();
            if (!b.enabled) continue;
            b.frames=sds::decode(live.x,live.y,live.span,b.cfg);
            float top=44+(height-25)*b.position/100;
            d.fill(24,top,width-24,24,withAlpha(black,205));
            if (page=="SIGNAL" && bus==i && (field==1 || field==3)) {
                int k=field==1?b.cfg.source:b.cfg.second;
                double v=field==1?b.cfg.threshold:b.cfg.threshold2;
                if (k>=0) d.fill(0,44+height*(.5-(v/scale(k)+pos(k))/8),width,2,channel[k]);
            }
            float next=74;
            d.text(26,top+12,"Bus"+n(i),16,cyan);
            for (auto& f:b.frames) {
                float left=std::max(74.f,float(width*f.start)),right=float(width*f.end);
                if (right<=left || left<next) continue;
                g.strokeRoundRect(d.rect(left,top,right-left,24),4*d.s,d.s,grey);
                auto word=[&](const std::string& text,Color col) {
                    if (next+(text.size()+1)*10>right) {d.fill(right-4,top+10,4,4,red);return false;}
                    d.text(next,top+12,text,16,col);next+=(text.size()+1)*10;
                    return true;
                };
                next=left+2;
                if (f.address>=0)
                    word(number(f.address,b.format)+(b.cfg.includeRW?"":f.read?"(R)":"(W)")+(f.ack[0]?" A":" N"),
                         f.read?yellow:channel[3]);
                for (size_t j=0;j<f.data.size();++j) {
                    std::string ack=f.address<0?"":f.ack[j+1]?" A":" N";
                    if (!word(number(f.data[j],b.format)+ack,f.error.empty()?white:red)) break;
                }
            }
        }
        g.popClip();
        if (!resultList) return;
        auto& b=buses[bus];
        bool uart=b.cfg.protocol=="UART";
        int count=int(b.frames.size());
        float top=44+height;
        resultOffset=std::clamp(resultOffset-d.wheel(0,top,width,108),0,std::max(0,count-3));
        d.fill(0,top,width,108,rgba(15,15,15));
        d.fill(0,top,width,24,surface);
        d.text(6,top+12,"Bus"+n(bus),16,cyan);
        d.text(62,top+12,"TIME",16,cyan);
        d.text(207,top+12,uart?"Channel":"Address",16,cyan);
        d.text(322,top+12,uart?"RX/TX":"R/W",16,cyan);
        d.text(405,top+12,"DATA",16,cyan);
        if (!count) d.text(62,top+50,b.enabled?"No decoded frames":"Bus Off",17);
        for (int j=resultOffset;j<std::min(resultOffset+3,count);++j) {
            auto& f=b.frames[j];
            float y=top+38+26*(j-resultOffset);
            d.text(6,y,std::to_string(j+1),16);
            d.text(62,y,formatSI((f.start-.5)*live.span+bench::delay(props),"s"),17,white,0,137);
            Color color=uart?channel[f.channel]:f.read?yellow:channel[3];
            d.text(207,y,uart?ch(f.channel):number(f.address,b.format)+(f.ack[0]?" A":" N"),16,color,0,110);
            d.text(322,y,uart?(f.channel==b.cfg.source?"RX":"TX"):(f.read?"R":"W"),16,color);
            std::string data;
            for (size_t k=0;k<f.data.size();++k) {
                if (data.size()>35) {data+="...";break;}
                data+=number(f.data[k],b.format)+(uart?" ":f.ack[k+1]?" A  ":" N  ");
            }
            d.text(405,y,data+f.error,17,f.error.empty()?white:red,0,width-412);
        }
    }
    void measurements(LCD& d,float width) {
        int k=measureCh;
        auto stat=app.sim.scopeStatus.find(pid);
        double noise=stat==app.sim.scopeStatus.end()?0:stat->second.noiseRms[k];
        auto m=bench::measurements(live.x,{live.y[k],{}},0,span(),.25,.75,false,{noise,0});
        d.fill(0,472,width,64,surface);
        const int items[]={1,16,22,24,6,7};
        for (int i=0;i<6;++i) {
            int id=items[i]; float x=width*i/6+6;
            double v=m[id];
            if (id==16 || id==22 || id==24) v*=probes[probe[k]];
            d.text(x,488,ch(k)+" "+bench::measurementName(id),17,channel[k],0,width/6-9);
            d.text(x,516,std::isfinite(v)?formatSI(v,bench::measurementUnit(id)):"--",18,white,0,width/6-9);
        }
    }
    void lcd(SdsFace& face) {
        LCD d(face,*this);
        auto& g=face.g;
        auto area=d.rect(0,0,1024,600);
        g.pushClip(area);
        g.fillRect(area,black);
        float width=side() && !floatMenu?824:1024, height=measure?428:492;
        bool allow=drop.empty() && options.empty() && !quick();
        if (side() && floatMenu && d.rect(824,44,200,492).contains(face.in.mouse)) allow=false;
        if (decodeOn && resultList) height-=108;
        if (zoom) {
            plot(d,d.rect(0,44,width,height/3),false,allow);
            plot(d,d.rect(0,44+height/3,width,2*height/3),true,allow);
        } else plot(d,d.rect(0,44,width,height),false,allow);
        if (decodeOn) decodeScreen(d,width,height);
        if (measure) measurements(d,width);
        if (quick() && d.hit(0,44,1024,84)) open("");
        descriptors(d);
        toolbar(d);
        menu(d);
        if (showCursors && options.empty() && field<0) {
            if (select) cursor=(cursor+1)%4;
            cursors[cursor]=std::clamp(cursors[cursor]+encoder*.005,0.,1.);
        } else if (encoder && options.empty() && field<0) intensity=std::clamp(intensity+encoder,0,100);
        if (SDL_GetTicks()<until) {
            d.fill(230,65,385,45,surface);
            d.text(423,87,message,18,white,1,375);
        }
        if (light<100) g.fillRect(area,withAlpha(black,255*(100-light)/100));
        g.popClip();
        if (!images.pending.empty()) {images.capture(g,area);note(images.message);}
    }
    void draw(Rect body) {
        auto* part=app.doc.part(pid);
        if (!part || part->type!="sds824xhd" || app.readOnly) {app.ui.closeInstrumentWindow();return;}
        props=part->effectiveProps();
        SdsFace face(app,body);
        if (power) acquire();
        controls(face);
        if (power) lcd(face);
        if (!face.in.down) drag=-1;
    }
};
} // namespace
void App::openSds(int pid) {
    auto scope=std::make_shared<SdsScope>(*this,pid);
    ui.openInstrumentWindow(pid,"sds824xhd","SIGLENT SDS824X HD / "+doc.part(pid)->label,
                            1360,755,[scope](Rect body){scope->draw(body);});
}
