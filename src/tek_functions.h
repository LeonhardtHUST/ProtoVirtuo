#pragma once
#include "gfx.h"
#include "i18n.h"
#include "scope_measurements.h"
#include "tek_menu.h"
#include "tek_storage.h"
#include "tools.h"
#include <deque>
#include <functional>

namespace tek {

// TBS1000B non-EDU Function menu. See docs/TBS1052B-functions.md
// for the front-panel evidence, record timing and USB boundary.
struct Functions {
    Storage usb;
    bool logging = false, singleComplete = false, saveImage = false, saveWave = false;
    int logged = 0, logFolder = 0, imageFormat = 0;
    double logStart = 0, delay = 0;
    using Samples = std::vector<float>;
    std::array<double,2> voltsDiv{1,1}, position{};
    double mathScale = 1, mathPosition = 0, cursorA = .25, cursorB = .75;
    std::array<bool,3> visible{true,true,true};

    struct Counter {
        bool on = true;
        double level = 0, hz = 0;
        void read(const Samples& x,const Samples& y,double span,double noise) {
            hz = 0;
            if (!on || x.size()!=y.size() || x.size()<3 || !(span>0)) return;
            const auto bounds = std::minmax_element(y.begin(),y.end());
            if (*bounds.second-*bounds.first<=std::max(1e-7,noise*5)) return;
            // A record can begin and end exactly at the rising threshold.
            // Measure like-polarity edges, trying the falling edge if needed.
            const double dead = noise*2.5;
            for (int sign : {1,-1}) {
                double first = 0, last = 0, cross = -1;
                int count = 0;
                bool armed = sign*(y.front()-level)<=-dead;
                for (size_t i=1;i<x.size();++i) {
                    if (x[i]<=x[i-1]) return;
                    double a = sign*(y[i-1]-level), b = sign*(y[i]-level);
                    if (b<=-dead) { armed = true; cross = -1; }
                    if (armed && a<=0 && b>0) cross = x[i-1]-(x[i]-x[i-1])*a/(b-a);
                    if (!armed || cross<0 || b<dead) continue;
                    last = cross;
                    if (count++==0) first = cross;
                    armed = false;
                    cross = -1;
                }
                if (count>1 && last>first) {
                    hz = (count-1)/((last-first)*span);
                    return;
                }
            }
        }
    } counter[2];

    // Firmware N_FUNCTION_TRENDPLOT_SOURCE1 and the single/dual
    // measurement groups, indexed using scope_measurements.h.
    static constexpr int single[] = {-1,0,1,16,21,20,6,7,28,29,27,26,22,25,10,11,24,33,8,9,17,23,32,12,14,15,30,31,18,19};
    static constexpr int pair[] = {-1,2,4,5,3,13};
    static constexpr int sources[][2] = {{0,1},{1,0},{2,0},{0,1},{1,0},{0,2},{2,0},{1,2},{2,1}};
    struct Plot {
        int source = 0, type = 0;
        std::deque<double> points;
        double lo = 0, hi = 0, mean = 0;
        long long n = 0;
        int measurement() const { return source<3 ? single[type] : pair[type]; }
        void clear() { points.clear(); n = 0; }
        void add(double v) {
            if (!std::isfinite(v)) return;
            lo = n ? std::min(lo,v) : v;
            hi = n ? std::max(hi,v) : v;
            mean += (v-mean)/++n;
            if (points.size()>=640) points.pop_front();
            points.push_back(v);
        }
    } plots[2];
    bool trending = false;

    struct Mask {
        Samples x, low, high;
        void capture(const Samples& grid,const Samples& y,double dx,double dy) {
            x = grid;
            low.resize(x.size());
            high.resize(x.size());
            // Sliding extrema over the horizontal tolerance in screen divisions.
            std::deque<size_t> minima, maxima;
            size_t j = 0;
            for (size_t i=0;i<x.size();++i) {
                while (j<x.size() && x[j]<=x[i]+dx) {
                    while (!minima.empty() && y[minima.back()]>=y[j]) minima.pop_back();
                    while (!maxima.empty() && y[maxima.back()]<=y[j]) maxima.pop_back();
                    minima.push_back(j);
                    maxima.push_back(j++);
                }
                while (x[minima.front()]<x[i]-dx) minima.pop_front();
                while (x[maxima.front()]<x[i]-dx) maxima.pop_front();
                low[i] = y[minima.front()]-dy;
                high[i] = y[maxima.front()]+dy;
            }
        }
        bool pass(const Samples& grid,const Samples& y) const {
            size_t j = 1;
            for (size_t i=0;i<grid.size();++i) {
                while (j+1<x.size() && x[j]<grid[i]) ++j;
                double u = std::clamp(double(grid[i]-x[j-1])/(x[j]-x[j-1]),0.,1.);
                auto limit = [&](const Samples& edge) { return (1-u)*edge[j-1]+u*edge[j]; };
                if (y[i]<limit(low) || y[i]>limit(high)) return false;
            }
            return true;
        }
    } refs[2];
    int source = 0, compare = 0, templateSource = 0, destination = 0;
    int logSource = 0, duration = 0, stopMode = 3, stopAt[3]{1,1,1};
    int vertical = 2, horizontal = 1;
    bool testing = false, show = false, more = false, setupMore = false;
    long long total = 0, fail = 0;
    double start = 0, lastTime = -1;
    std::string view, message, messagePage;
    Uint64 messageUntil = 0;
    Mask firstRef;
    int dualSource = 0;
    bool firstSaved = false;

    static bool ordered(const Samples& x,const Samples& y) {
        return x.size()>1 && x.size()==y.size() &&
               std::adjacent_find(x.begin(),x.end(),std::greater_equal<float>())==x.end();
    }
    double scale(int k) const { return k==2 ? mathScale : voltsDiv[k]; }

    void update(Menu& m,const SimResult& sim,int pid,double span,const Samples& math,bool running) {
        static const Menu::Strings names{"Ch1","Ch2","Math"};
        static const Menu::Strings trendSources{"CH1","CH2","Math","CH1 CH2","CH2 CH1","CH1 Math","Math CH1","CH2 Math","Math CH2"};
        const Samples none;
        auto tx = sim.scopeX.find(pid);
        auto ty = sim.scope.find(pid);
        const auto& x = tx==sim.scopeX.end() ? none : tx->second;
        auto wave = [&](int k) -> const Samples& {
            if (k==2) return math;
            return ty!=sim.scope.end() ? ty->second[k] : none;
        };
        auto status = sim.scopeStatus.find(pid);
        auto noise = [&](int k) { return k==2 || status==sim.scopeStatus.end() ? 0. : status->second.noiseRms[k]; };
        auto ref = [](int slot) { return slot?"Ref B":"Ref A"; };
        auto back = [&](int row,const std::string& name) { if (m.button(row,"Back")) m.open(name); };
        auto notify = [&](const std::string& text) {
            messagePage = m.page;
            message = text;
            messageUntil = SDL_GetTicks()+2200;
        };
        usb.update(m);
        if (logging && !usb.mounted) { logging = false; notify("USB removed - logging stopped"); }
        auto noUSB = [&] { notify("USB flash drive not connected"); };
        auto save = [&] {
            compare = destination;
            testing = false;
            total = fail = 0;
            show = true;
            notify(std::string("Template saved to ")+ref(destination));
        };
        if (m.page=="Function") {
            for (auto item : {std::pair{0,"Limit Test"},{1,"Data Logging"},{2,"Counter"},{3,"TrendPlot"}})
                if (m.button(item.first,item.second)) m.open(item.second);
        } else if (m.page=="Counter") {
            for (int k=0;k<2;++k) {
                auto& c = counter[k];
                if (m.button(k,names[k],c.on?"On":"Off")) c.on = !c.on;
                int ticks = m.adjust(2+k,names[k]+" Trigger",formatSI(c.level,"V"));
                c.level = std::clamp(c.level+.02*voltsDiv[k]*ticks,-300.,300.);
            }
        } else if (m.page=="TrendPlot") {
            if (m.button(0,"TrendPlot",trending?"Run":"Stop")) {
                trending = !trending;
                if (trending) for (auto& p : plots) p.clear();
            }
            for (int k=0;k<2;++k) {
                auto& p = plots[k];
                const auto number = std::to_string(k+1);
                int old = p.source;
                if (m.choose(1+2*k,"Source"+number,trendSources,p.source)) {
                    if ((old<3)!=(p.source<3)) p.type = 0;
                    p.clear();
                }
                Menu::Strings types;
                auto append = [&](int i) { types.push_back(i<0?"None":bench::measurementName(i)); };
                if (p.source<3) for (int i : single) append(i);
                else for (int i : pair) append(i);
                if (m.choose(2+2*k,"Type"+number,types,p.type)) p.clear();
            }
        } else if (m.page=="Data Logging") {
            if (m.button(0,"Data Logging",logging?"On":"Off")) {
                if (logging) logging = false;
                else if (!visible[logSource]) notify(names[logSource]+" OFF");
                else if (!usb.mounted) noUSB();
                else {
                    logging = true;
                    logged = 0;
                    logStart = sim.time;
                    logFolder = usb.folder;
                }
            }
            if (m.button(1,"Source",names[logSource]) && !logging) logSource = (logSource+1)%3;
            static const Menu::Strings times = [] {
                Menu::Strings list;
                for (int t=1;t<=16;++t) list.push_back(std::to_string(30*t)+" min");
                for (int t=9;t<=24;++t) list.push_back(std::to_string(t)+" h");
                list.push_back("Infinite");
                return list;
            }();
            if (logging) m.button(2,"Duration",times[duration]);
            else m.choose(2,"Duration",times,duration);
            if (m.button(3,"Select Folder") && !logging) {
                if (usb.mounted) usb.open(m);
                else noUSB();
            }
            if (m.prompt.empty() && (logging || logged)) m.prompt = "Records saved   "+std::to_string(logged);
            back(4,"Function");
        } else if (m.page=="Limit Test") {
            if (!more) {
                if (m.button(0,"Source",names[source])) { source = (source+1)%3; testing = false; }
                if (m.button(1,"Compare To",ref(compare))) { compare ^= 1; testing = false; }
                if (m.button(2,"Run/Stop Test",testing?"Run":"Stop")) {
                    if (testing) testing = false;
                    else if (refs[compare].x.empty()) notify("Set up a template first");
                    else if (!running || !ordered(x,wave(source))) notify("No continuous acquisition");
                    else { testing = true; total = fail = 0; start = sim.time; }
                }
                if (m.button(3,"Template Setup")) { setupMore = false; m.open("Template Setup"); }
            } else {
                if (m.button(0,"Action on Violation")) m.open("Action on Violation");
                if (m.button(1,"Stop After")) m.open("Stop After");
                back(3,"Function");
            }
            if (m.button(4,"- more -",more?"page 2 of 2":"page 1 of 2")) more = !more;
        } else if (m.page=="Template Setup") {
            if (!setupMore) {
                if (m.button(0,"Source",names[templateSource])) templateSource = (templateSource+1)%3;
                auto tolerance = [&](int index,const char* label,int& value,int max) {
                    value = std::clamp(value+m.adjust(index,label,num(value*.05,2)+" div"),0,max);
                };
                tolerance(1,"V Limit",vertical,160);
                tolerance(2,"H Limit",horizontal,200);
                if (m.button(3,"Apply Template",ref(destination))) {
                    if (!ordered(x,wave(templateSource))) notify("No continuous acquisition");
                    else {
                        refs[destination].capture(x,wave(templateSource),.005*horizontal,.05*vertical*scale(templateSource));
                        save();
                    }
                }
            } else {
                if (m.button(0,"Destination",ref(destination))) destination ^= 1;
                if (m.button(1,"Display Template",show?"On":"Off")) show = !show;
                if (m.button(2,"Dual Ref")) { firstSaved = false; m.open("Dual Ref"); }
                back(3,"Limit Test");
            }
            if (m.button(4,"- more -",setupMore?"page 2 of 2":"page 1 of 2")) setupMore = !setupMore;
        } else if (m.page=="Dual Ref") {
            if (m.button(0,"Source",names[dualSource])) dualSource = (dualSource+1)%3;
            if (m.button(1,"Save First")) {
                if (!ordered(x,wave(dualSource))) notify("No continuous acquisition");
                else {
                    firstRef.capture(x,wave(dualSource),.005*horizontal,.05*vertical*scale(dualSource));
                    firstSaved = true;
                    notify("First source saved");
                }
            }
            if (m.button(2,"Save Second")) {
                if (!firstSaved) notify("Save first source");
                else if (!ordered(x,wave(dualSource))) notify("No continuous acquisition");
                else {
                    // Interpolate the first saved envelope on the second grid.
                    auto& mask = refs[destination];
                    mask.capture(x,wave(dualSource),.005*horizontal,.05*vertical*scale(dualSource));
                    size_t j = 1;
                    for (size_t i=0;i<x.size();++i) {
                        while (j+1<firstRef.x.size() && firstRef.x[j]<x[i]) ++j;
                        double u = std::clamp(double(x[i]-firstRef.x[j-1])/(firstRef.x[j]-firstRef.x[j-1]),0.,1.);
                        auto bound = [&](const Samples& edge) { return float((1-u)*edge[j-1]+u*edge[j]); };
                        mask.low[i] = std::min(mask.low[i],bound(firstRef.low));
                        mask.high[i] = std::max(mask.high[i],bound(firstRef.high));
                    }
                    save();
                }
            }
            back(4,"Template Setup");
        } else if (m.page=="Stop After") {
            static const Menu::Strings modes{"Waveforms","Violations","Time","Manual"};
            m.choose(0,"Stop After",modes,stopMode);
            if (stopMode<3) {
                auto& n = stopAt[stopMode];
                n = std::clamp(n+m.adjust(1,modes[stopMode],std::to_string(n)+(stopMode==2?" s":"")),1,1000000);
            }
            back(4,"Limit Test");
        } else if (m.page=="Action on Violation") {
            auto action = [&](int i,const char* label,bool& enabled) {
                if (m.button(i,label,enabled?"On":"Off")) {
                    if (enabled || usb.mounted) enabled = !enabled;
                    else noUSB();
                }
            };
            action(0,"Save Image",saveImage);
            action(1,"Save Waveform",saveWave);
            m.choose(2,"File Format",{"BMP","JPEG"},imageFormat);
            if (m.button(3,"Select Folder")) {
                if (usb.mounted) usb.open(m);
                else noUSB();
            }
            back(4,"Limit Test");
        }
        if (m.page==messagePage && SDL_GetTicks()<messageUntil) m.prompt = message;
        view = m.page.empty() ? m.last : m.page;
        if (view=="Counter") for (int k=0;k<2;++k)
            counter[k].read(x,wave(k),span,noise(k));
        if (sim.time<lastTime) testing = trending = logging = false;
        using Trigger = SimResult::TriggerState;
        auto trigger = status!=sim.scopeStatus.end()?status->second.trigger:Trigger::Armed;
        bool newSingle = trigger==Trigger::Complete && !singleComplete;
        singleComplete = trigger==Trigger::Complete;
        if (lastTime==sim.time && !newSingle) return;
        lastTime = sim.time;
        auto record = [&](int dir,int k) {
            return usb.record(dir,x,wave(k),span,scale(k),k==2?mathPosition:position[k],sim.time,delay);
        };
        if (logging) {
            int seconds = duration<16 ? (duration+1)*1800 : (duration-7)*3600;
            if (duration<32 && sim.time-logStart>=seconds) {
                logging = false;
                notify("Data logging completed");
            } else if (((running && trigger==Trigger::Triggered) || newSingle) &&
                       x.size()>1 && x.size()==wave(logSource).size()) {
                if (record(logFolder,logSource)) ++logged;
                else logging = false;
            }
        }
        if (!running) return;
        if (testing && stopMode==2 && sim.time-start>=stopAt[2]) testing = false;
        if (testing && ordered(x,wave(source))) {
            ++total;
            if (!refs[compare].pass(x,wave(source))) {
                ++fail;
                if (saveWave && !record(usb.folder,source)) saveWave = false;
                if (saveImage && !usb.image(imageFormat)) saveImage = false;
            }
            if ((stopMode==0 && total>=stopAt[0]) || (stopMode==1 && fail>=stopAt[1])) testing = false;
        }
        if (trending) for (auto& p : plots) {
            const int id = p.measurement();
            if (id<0) continue;
            int a = sources[p.source][0], b = sources[p.source][1];
            const auto result = bench::measurements(x,{wave(a),wave(b)},0,span,cursorA,cursorB,false,{noise(a),noise(b)});
            p.add(result[id]);
        }
    }

    // Layout follows the four Function screen captures in the TBS1000B
    // datasheet. The caller draws the surrounding menu and status bars.
    bool draw(Gfx& g,Rect grid) const {
        if (usb.draw(g,grid)) return true;
        const auto black = rgba(7,5,9), blue = rgba(66,77,145), white = rgba(251,251,251);
        const uint32_t colors[]{rgba(255,237,30),rgba(74,234,245)};
        float s = std::min(grid.w/660,grid.h/400);
        if (!(s>0)) return false;
        auto label = [&](float x,float y,const std::string& text,float size,uint32_t color) {
            g.text({x,y},text,size*s,color);
        };
        if (view=="Counter" || view=="TrendPlot") {
            bool freq = view=="Counter";
            auto active = [&](int k){ return freq ? counter[k].on : plots[k].measurement()>=0; };
            int count = active(0)+active(1);
            g.pushClip(grid);
            g.fillRect(grid,blue);
            if (!count) g.fillRect(grid,black);
            float h = grid.h/std::max(count,1), top = grid.y;
            for (int k=0;k<2;++k) {
                if (!active(k)) continue;
                Rect row(grid.x,top,grid.w,h);
                top += h;
                g.fillRect(row,black);
                if (freq) {
                    Rect caption(row.x+30*s,row.y+18*s,174*s,44*s);
                    g.fillRoundRect(caption,8*s,rgba(42,43,52));
                    g.strokeRoundRect(caption,8*s,s,white);
                    label(caption.x+14*s,caption.y+20*s,std::to_string(k+1)+"   Frequency",17,colors[k]);
                    Rect digits(row.x+20*s,row.y+57*s,356*s,76*s);
                    g.fillRoundRect(digits,8*s,black);
                    g.strokeRoundRect(digits,8*s,s,white);
                    double f = counter[k].hz;
                    std::string reading = "--";
                    if (f>0) {
                        const double factor = f>=1e6 ? 1e6 : f>=1000 ? 1000 : 1;
                        double scaled = f/factor;
                        reading = num(scaled,scaled>=100 ? 3 : scaled>=10 ? 4 : 5) +
                                  (factor==1e6 ? "MHz" : factor==1000 ? "kHz" : "Hz");
                    }
                    label(digits.x+15*s,digits.center().y,reading,48,colors[k]);
                } else {
                    const auto& p = plots[k];
                    const char* unit = bench::measurementUnit(p.measurement());
                    auto format = [&](double v) { return p.n ? formatSI(v,unit) : std::string("--"); };
                    Rect graph(row.x,row.y,row.w,row.h-30*s);
                    for (int j=1;j<10;++j) {
                        float x = graph.x+graph.w*j/10;
                        g.dashedLine({x,graph.y},{x,graph.b()},s,1*s,6*s,rgba(56,65,66));
                    }
                    for (int j=1;j<4;++j) {
                        float y = graph.y+graph.h*j/4;
                        g.dashedLine({graph.x,y},{graph.r(),y},s,s,6*s,rgba(56,65,66));
                    }
                    std::vector<Vec2> line;
                    for (size_t i=0;i<p.points.size();++i) {
                        double t = p.hi>p.lo ? (p.points[i]-p.lo)/(p.hi-p.lo) : .5;
                        line.emplace_back(graph.x+graph.w*i/std::max<size_t>(1,p.points.size()-1),
                                          graph.y+graph.h*(.92-.84*t));
                    }
                    if (line.size()>1) g.polyline(line,1.5f*s,colors[k]);
                    label(graph.x+6*s,graph.y+11*s,"Scale_max"+std::to_string(k+1)+" "+format(p.hi),15,colors[k]);
                    label(graph.x+6*s,graph.b()-11*s,"Scale_min"+std::to_string(k+1)+" "+format(p.lo),15,colors[k]);
                    g.strokeRoundRect({row.x+2*s,graph.b()+2*s,row.w-4*s,26*s},5*s,s,white);
                    label(row.x+8*s,graph.b()+15*s,"TP"+std::to_string(k+1)+"   Min "+format(p.lo)+
                          "    Max "+format(p.hi)+"    Avg "+format(p.mean),16,colors[k]);
                }
                if (top<grid.b()-s) g.fillRect({row.x,top-2*s,row.w,2*s},blue);
            }
            g.popClip();
            return true;
        }
        if (view=="Limit Test" || view=="Template Setup" || view=="Stop After" || view=="Action on Violation" || view=="Dual Ref") {
            const auto& mask = refs[compare];
            g.pushClip(grid);
            if ((show || testing) && mask.x.size()>1) {
                double shift = source==2 ? mathPosition : position[source];
                auto y = [&](float v){ return grid.center().y-grid.h/8*(shift+v/scale(source)); };
                for (size_t i=1;i<mask.x.size();++i) {
                    float a = grid.x+mask.x[i-1]*grid.w, b = grid.x+mask.x[i]*grid.w;
                    g.fillConvex({{a,float(y(mask.high[i-1]))},{b,float(y(mask.high[i]))},
                                  {b,float(y(mask.low[i]))},{a,float(y(mask.low[i-1]))}},white);
                }
            }
            if (total || testing) {
                Rect box(grid.x+2*s,grid.b()-66*s,141*s,64*s);
                g.fillRoundRect(box,5*s,black);
                g.strokeRoundRect(box,5*s,s,white);
                label(box.x+7*s,box.y+12*s,"Total   "+std::to_string(total),16,white);
                label(box.x+7*s,box.y+32*s,"Pass   "+std::to_string(total-fail),16,rgba(79,255,82));
                label(box.x+7*s,box.y+52*s,"Fail     "+std::to_string(fail),16,rgba(255,81,85));
            }
            g.popClip();
        }
        return false;
    }
};
} // namespace tek
