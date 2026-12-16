#pragma once
#include "gfx.h"
#include "partlib.h"
#include "tek_menu.h"
#include "stb_image_write.h"
#include <set>
#include <sstream>
#include <iomanip>

namespace tek {
// Virtual /usb0/. No host file names, paths or native device access.
struct Storage {
    using Samples = std::vector<float>;
    enum Kind { Folder, Setup, Wave, Picture };
    struct File {
        Kind kind;
        int id, parent;
        std::string name, data;
        Props props;
        double span = 0, scale = 1, shift = 0, delay = 0, stamp = 0;
        size_t size() const {
            size_t bytes = data.size();
            for (const auto& p : props) bytes += p.first.size()+p.second.size()+2;
            return bytes;
        }
    };
    static constexpr size_t capacity = 16*1024*1024, maxFiles = 512;
    static constexpr const char* absent = "USB flash drive not connected";
    bool mounted = false;
    int folder = 0, selected = 0, serial = 0;
    std::vector<File> files, pending;
    bool jpeg = false, inkSaver = false, full = false;
    std::string message;
    Uint64 until = 0;
    void note(std::string s) {
        message = std::move(s);
        until = SDL_GetTicks()+2200;
    }
    std::string toggle() {
        mounted = !mounted;
        pending.clear();
        folder = selected = 0;
        until = 0;
        return mounted ? "Virtual USB flash drive connected" : "USB flash drive removed";
    }
    File* find(int id) {
        for (auto& f : files) if (f.id==id) return &f;
        return nullptr;
    }
    bool exists(int parent,const std::string& name,int except = 0) const {
        for (auto& f : files) if (f.parent==parent && f.id!=except && f.name==name) return true;
        return false;
    }
    std::string next(int parent,const std::string& prefix,const std::string& suffix) const {
        std::set<std::string> taken;
        for (const auto& f : files) if (f.parent==parent) taken.insert(f.name);
        for (size_t i=0;i<=files.size();++i) {
            auto name = prefix+std::to_string(10000+i).substr(1)+suffix;
            if (!taken.count(name)) return name;
        }
        return {};
    }
    File create(Kind kind,int parent,const std::string& name) {
        return {kind,++serial,parent,name,{},{}};
    }
    size_t used() const {
        size_t n = 0;
        for (auto& f : files) n += f.size();
        return n;
    }
    bool commit(std::vector<File>& batch,bool focus = true) {
        if (!mounted) { note(absent); return false; }
        size_t n = used();
        for (auto& f : batch) n += f.size();
        if (files.size()+batch.size()>maxFiles || n>capacity) {
            note("USB flash drive full");
            return false;
        }
        for (auto& f : batch) {
            if (exists(f.parent,f.name)) { note("Name already exists"); return false; }
        }
        if (focus && batch.front().parent==folder) selected = batch.front().id;
        for (auto& f : batch) files.push_back(std::move(f));
        return true;
    }
    static bool encode(File& f,const Samples& x,const Samples& y,double span,double scale,double shift,double delay) {
        if (x.size()!=y.size() || y.size()<2 || !(span>0)) return false;
        f.span = span; f.scale = scale; f.shift = shift; f.delay = delay;
        std::ostringstream csv;
        csv.imbue(std::locale::classic());
        csv << std::setprecision(12);
        for (size_t i=0;i<x.size();++i) csv << ((x[i]-.5)*span+delay) << ',' << y[i] << "\r\n";
        f.data = csv.str();
        return true;
    }
    bool record(int dir,const Samples& x,const Samples& y,double span,double scale,double shift,double stamp,double delay) {
        if (!mounted) { note(absent); return false; }
        if (dir && !find(dir)) { note("Folder not found"); return false; }
        auto f = create(Wave,dir,next(dir,"TEK",".CSV"));
        f.stamp = stamp;
        if (!encode(f,x,y,span,scale,shift,delay)) { note("No waveform"); return false; }
        std::vector<File> batch;
        batch.push_back(std::move(f));
        return commit(batch,false);
    }
    static std::string suffix(int action,int format) {
        if (action==0) return "";
        if (action==1) return format ? ".JPG" : ".BMP";
        return action==2 ? ".SET" : ".CSV";
    }
    std::string filename(int action,int format) const {
        return next(folder,action==0?"ALL":"TEK",suffix(action,format));
    }
    template<class Scope>
    void save(int action,int source,int format,Scope& scope) {
        if (!mounted) return note(absent);
        if (!pending.empty()) return note("USB busy");
        std::vector<File> batch;
        auto name = filename(action,format);
        int dir = folder;
        auto part = [&](const std::string& tag) { return action==0?"F"+name.substr(3)+tag:name; };
        if (action==0) {
            batch.push_back(create(Folder,dir,name));
            dir = batch.front().id;
        }
        if (action==0 || action==2) {
            batch.push_back(create(Setup,dir,part("TEK.SET")));
            batch.back().props = scope.props;
        }
        if (action==0 || action==3) {
            static const char* tags[] = {"CH1.CSV","CH2.CSV","MTH.CSV","FFT.CSV","RFA.CSV","RFB.CSV"};
            for (int k=0;k<6;++k) {
                if (action==3 && k!=source) continue;
                if (!action && (k==3 || (k<3?!scope.visible(k):!scope.refs[k-4].visible))) continue;
                auto f = create(Wave,dir,part(tags[k]));
                const auto& y = scope.signal(k);
                bool valid;
                if (k==3) {
                    Samples bins(y.size());
                    for (size_t i=0;i<bins.size();++i) bins[i]=float(i)/std::max<size_t>(1,bins.size()-1);
                    valid = encode(f,bins,y,scope.fft.rate/2,10,2,scope.fft.rate/4);
                } else if (k>=4) {
                    auto& r = scope.refs[k-4];
                    valid = encode(f,r.x,y,r.span,r.scale,r.shift,r.delay);
                } else valid = encode(f,scope.xs,y,scope.span,scope.scale(k),scope.position(k),scope.delay);
                if (valid) batch.push_back(std::move(f));
                else if (action==3) return note("No waveform");
            }
        }
        if (action<2) {
            batch.push_back(create(Picture,dir,part("TEK"+suffix(1,format))));
            pending = std::move(batch);
            jpeg = format!=0;
            inkSaver = scope.utility.inkSaver;
        } else if (commit(batch)) note("Saved "+name);
    }
    bool image(int format) {
        if (!mounted) { note(absent); return false; }
        if (files.size()>=maxFiles || used()>=capacity || full) { note("USB flash drive full"); return false; }
        if (!pending.empty()) return true;
        pending.push_back(create(Picture,folder,filename(1,format)));
        jpeg = format!=0;
        inkSaver = false;
        return true;
    }
    // Commit a complete Save All only after the LCD draw has finished.
    void capture(Gfx& g,Rect screen) {
        if (pending.empty()) return;
        std::vector<File> batch;
        batch.swap(pending);
        g.flush();
        SDL_Rect rect{int(screen.x),int(screen.y),int(screen.w),int(screen.h)};
        auto* source = SDL_RenderReadPixels(g.renderer(),&rect);
        if (!source) return note("LCD capture failed");
        auto* dst = SDL_CreateSurface(800,480,SDL_PIXELFORMAT_RGB24);
        bool ok = dst && source->w==rect.w && source->h==rect.h &&
                  SDL_BlitSurfaceScaled(source,nullptr,dst,nullptr,SDL_SCALEMODE_LINEAR);
        SDL_DestroySurface(source);
        if (ok) {
            auto write = [](void* out,void* data,int n) {
                static_cast<std::string*>(out)->append(static_cast<const char*>(data),n);
            };
            auto& bytes = batch.back().data;
            auto* rgb = static_cast<unsigned char*>(dst->pixels);
            if (inkSaver) for (int i=0;i<800*480*3;++i) rgb[i]=255-rgb[i];
            ok = jpeg ? stbi_write_jpg_to_func(write,&bytes,800,480,3,rgb,90)
                      : stbi_write_bmp_to_func(write,&bytes,800,480,3,rgb);
        }
        SDL_DestroySurface(dst);
        if (!ok) return note("LCD capture failed");
        auto name = batch.front().name;
        full = !commit(batch,false);
        if (!full) note("Saved "+name);
    }
    template<class Scope>
    void saveRecall(Menu& m,int action,int source,int reference,int format,Scope& scope) {
        bool recall = action>=4;
        if (m.button(3,recall?"Select File":"Select Folder")) {
            if (mounted) open(m,recall?"Select File":"Select Folder");
            else note(absent);
            return;
        }
        File* f = find(selected);
        if (recall && !f) {
            for (auto& item : files)
                if (item.parent==folder && item.kind==(action==4?Setup:Wave)) f=&item;
        }
        auto name = recall ? (f?f->name:"") : filename(action,format);
        if (!m.button(4,recall?"Recall":"Save",mounted?name:"")) return;
        if (!mounted) return note(absent);
        if (!recall) return save(action,source,format,scope);
        if (!f || f->kind!=(action==4?Setup:Wave)) return note("Select a valid file");
        if (action==4) scope.app.setPartProps(scope.pid,f->props);
        else {
            auto& ref = scope.refs[reference];
            std::istringstream csv(f->data);
            csv.imbue(std::locale::classic());
            double time;
            char comma;
            float value;
            Samples x,y;
            while (csv>>time>>comma>>value && comma==',') {
                x.push_back(float(.5+(time-f->delay)/f->span));
                y.push_back(value);
            }
            if (x.size()<2 || !csv.eof()) return note("Invalid waveform");
            ref.x = std::move(x); ref.y = std::move(y);
            ref.span = f->span; ref.delay = f->delay; ref.scale = f->scale; ref.shift = f->shift;
            ref.visible = true;
        }
        note("Recalled "+name);
    }

    bool more = false, deleting = false, formatting = false, browser = false;
    std::string previous, renamePage, edit;
    int cursor = 0, symbol = 0;
    static constexpr const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.";
    static constexpr int letters = sizeof(alphabet)-1;
    static const char* operation(int i) {
        return i<letters?"Enter Character":i==letters?"Backspace":i==letters+1?"Delete Character":"Clear Name";
    }
    void open(Menu& m,const std::string& page = "Select Folder") {
        previous = m.page;
        m.open(page);
    }
    void rename(Menu& m,const File& f) {
        renamePage = m.page;
        m.open("Rename");
        edit = f.name;
        cursor = symbol = 0;
    }
    void editor(Menu& m,File& f) {
        symbol = std::clamp(symbol+m.ticks,0,letters+2);
        if (m.button(0,operation(symbol)) || m.push) {
            if (symbol<letters && edit.size()<12) edit.insert(edit.begin()+cursor++,alphabet[symbol]);
            else if (symbol==letters && cursor>0) edit.erase(--cursor,1);
            else if (symbol==letters+1) edit.erase(cursor,1);
            else if (symbol==letters+2) { edit.clear(); cursor=0; }
        }
        if (m.button(1,"<") && cursor>0) --cursor;
        if (m.button(2,">") && cursor<int(edit.size())) ++cursor;
        if (m.button(3,"OK")) {
            size_t n = edit.find('.');
            bool valid = n==std::string::npos ? !edit.empty() && edit.size()<=8 :
                         n>0 && n<=8 && edit.size()>n+1 && edit.size()<=n+4 && n==edit.rfind('.');
            if (!valid) note("Invalid file name");
            else if (exists(folder,edit,f.id)) note("Name already exists");
            else { f.name=edit; m.open(renamePage); }
        }
        if (m.button(4,"Back")) m.open(renamePage);
    }
    std::vector<const File*> listing() const {
        std::vector<const File*> list;
        if (folder) list.push_back(nullptr);
        for (auto& f : files) if (f.parent==folder) list.push_back(&f);
        return list;
    }
    static int index(const std::vector<const File*>& list,int id) {
        for (size_t i=0;i<list.size();++i) if ((list[i]?list[i]->id:0)==id) return int(i);
        return 0;
    }
    void browse(Menu& m) {
        const bool utility = m.page=="File Utilities";
        auto back = [&] { if (m.button(4,"Back")) m.open(utility?"Utility":previous); };
        if (!mounted) {
            m.prompt = absent;
            if (m.page=="Rename") m.open(renamePage);
            back();
            return;
        }
        if (m.page=="Rename") {
            if (auto* f=find(selected)) editor(m,*f);
            else m.open(renamePage);
            return;
        }
        if (formatting) {
            m.title = "Format?";
            m.prompt = "Erase all files on /usb0/?";
            if (m.button(0,"Yes")) {
                files.clear(); folder = selected = 0; full = false;
                formatting = false;
                note("Format complete");
            }
            if (m.button(1,"No")) formatting = false;
            return;
        }
        if (deleting && (m.ticks || m.push || (m.key>=0 && m.key!=2))) {
            deleting = false;
            return;
        }
        auto list = listing();
        if (!list.empty()) {
            auto* entry = list[std::clamp(index(list,selected)+m.ticks,0,int(list.size())-1)];
            selected = entry ? entry->id : 0;
        }
        auto* f = find(selected);
        if (!utility || !more) {
            if (m.button(0,"Change Folder") || m.push) {
                if (!f && folder) { selected=folder; folder=find(folder)->parent; }
                else if (f && f->kind==Folder) { folder=f->id; selected=0; }
                else if (f && m.page=="Select File") m.open(previous);
                else note("Select a folder");
            }
            if (m.page!="Select File" && m.button(1,"New Folder")) {
                std::string name = exists(folder,"NEW_FOL")?next(folder,"NEW_",""):"NEW_FOL";
                std::vector<File> batch{create(Folder,folder,name)};
                if (commit(batch)) rename(m,files.back());
                return;
            }
            if (utility) {
                if (m.button(2,deleting?"Confirm Delete":"Delete",f?f->name:"")) {
                    if (!f) note("Select a file or folder");
                    else if (!deleting) deleting = true;
                    else {
                        deleting = false;
                        if (std::any_of(files.begin(),files.end(),[&](const File& e){return e.parent==selected;}))
                            note("Folder not empty");
                        else { files.erase(files.begin()+(f-files.data())); selected=0; full=false; }
                    }
                    return;
                }
                if (m.button(3,"Rename",f?f->name:"") && f) rename(m,*f);
            }
        } else {
            if (m.button(0,"Format")) formatting = true;
            if (m.button(1,"Update Firmware")) note("Firmware update unavailable");
            if (m.button(3,"Back")) m.open("Utility");
        }
        if (utility) {
            if (m.button(4,"- more -",more?"page 2 of 2":"page 1 of 2")) more = !more;
        } else back();
    }
    bool editing = false;
    void update(Menu& m) {
        browser = m.page=="File Utilities" || m.page=="Select Folder" || m.page=="Select File" || m.page=="Rename";
        if (browser) browse(m);
        else more = deleting = formatting = false;
        editing = m.page=="Rename";
        if (SDL_GetTicks()<until && !formatting) m.prompt = message;
    }
    bool draw(Gfx& g,Rect grid) const {
        if (!browser || !mounted) return false;
        auto white = rgba(255,255,255), blue = rgba(52,72,145), yellow = rgba(255,245,55);
        float s = std::min(grid.w/640,grid.h/400);
        g.pushClip(grid);
        g.fillRect(grid,rgba(7,7,12));
        auto text = [&](float x,float y,const std::string& str,bool current=false) {
            g.text({grid.x+s*x,grid.y+s*y},str,18*s,current?yellow:white);
        };
        auto highlight = [&](float x,float y,float w) {
            g.fillRect({grid.x+x*s,grid.y+(y-14)*s,w*s,28*s},blue);
        };
        if (editing) {
            text(20,35,"Name");
            highlight(120+23*cursor,35,22);
            for (size_t i=0;i<edit.size();++i) text(124+23*i,35,edit.substr(i,1));
            for (int i=0;i<letters+3;++i) {
                float x = i<letters?30+54*(i%10):30+200*(i-letters);
                float y = i<letters?110+45*(i/10):330;
                if (symbol==i) highlight(x-5,y,i<letters?26:180);
                text(x,y,i<letters?std::string(1,alphabet[i]):operation(i),i==symbol);
            }
        } else {
            std::string path;
            for (int id=folder;id;) {
                auto it = std::find_if(files.begin(),files.end(),[&](const File& f){return f.id==id;});
                if (it==files.end()) break;
                path = it->name+"/"+path;
                id = it->parent;
            }
            if (path.size()>40) path = "..."+path.substr(path.size()-37);
            text(12,22,"/usb0/"+path,true);
            auto list = listing();
            int sel = index(list,selected), first = std::max(0,sel-10);
            for (int i=first;i<std::min(first+11,int(list.size()));++i) {
                auto* f = list[i];
                float y = 64+28*(i-first);
                if (i==sel) highlight(8,y,618);
                text(18,y,f?f->name:"↑ Up",i==sel);
                text(250,y,!f || f->kind==Folder?"<DIR>":std::to_string(f->size())+" B");
                if (f && f->stamp>0) text(434,y,std::to_string(f->stamp)+" s");
            }
            text(12,380,std::to_string(files.size())+" / "+std::to_string(maxFiles)+" entries     "+
                 std::to_string((capacity-used())/1024)+" KiB free");
        }
        g.popClip();
        return true;
    }
};
} // namespace tek
