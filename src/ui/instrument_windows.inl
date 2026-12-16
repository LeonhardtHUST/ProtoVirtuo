// The canvas and all panels share one SDL window. Route a gesture to its
// original owner until release, even if the pointer crosses another panel.
void UI::fitPanel(InstrumentWindow& item, bool center) {
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    const float edge = 6*s;
    const float top = height >= 480*s ? 52*s : edge;
    const float bottom = height >= 480*s ? height - 66*s : height - edge;
    const float maxW = std::max(1.f,width - 2*edge);
    const float maxH = std::max(1.f,bottom - top - 46*s);
    float fit = std::min(maxW / item.panel.w, maxH / (item.panel.h-46)) / s;
    item.zoom = std::min(fit,std::clamp(item.zoom,.55f,1.6f));
    Rect& r = item.bounds;
    r.w = item.panel.w*s*item.zoom;
    r.h = 46*s + (item.collapsed ? 0.f : (item.panel.h-46)*s*item.zoom);
    if (center) {
        float stagger = 32*s*(instruments_.size()%5);
        r.x = (width-r.w)/2 + stagger;
        r.y = (height-r.h)/2 + stagger;
    }
    r.x = std::clamp(r.x,edge,std::max(edge,width-edge-r.w));
    r.y = std::clamp(r.y,top,std::max(top,bottom-r.h));
}

void UI::raisePanel(int pid) {
    auto found = std::find_if(instruments_.begin(),instruments_.end(),
                              [=](const auto& p){return p.pid==pid;});
    if (found==instruments_.end()) return;
    std::rotate(found,found+1,instruments_.end());
    std::stable_partition(instruments_.begin(),instruments_.end(),[](const auto& p){return !p.pinned;});
}

void UI::openInstrumentWindow(int pid, const std::string& type, const std::string& title,
                              float w, float h, std::function<void(Rect)> draw) {
    clearFocus();
    activePanel_ = pid;
    for (auto& p : instruments_) if (p.pid==pid) {
        p.collapsed = false;
        if (p.panel.id==type) p.panel.title = title;
        else p.panel = {type,title,w,h,std::move(draw)};
        fitPanel(p,false);
        raisePanel(pid);
        return;
    }
    if (auto saved = closedInstruments_.extract(pid); saved && saved.mapped().id==type)
        draw = std::move(saved.mapped().draw);
    InstrumentWindow p{pid,{type,title,w,h,std::move(draw)},{}};
    fitPanel(p,true);
    instruments_.push_back(std::move(p));
    raisePanel(pid);
}

void UI::clearInstruments() {
    if (activePanel_>=0) clearFocus();
    instruments_.clear();
    closedInstruments_.clear();
    activePanel_ = pointerPanel_ = capturePanel_ = -1;
    panelDrag_ = PanelDrag::None;
}

void UI::routeInstrumentInput() {
    panelInput_ = *in;
    routed_ = false;
    pointerPanel_ = -1;
    if (instrumentExists) {
        for (auto it=closedInstruments_.begin(); it!=closedInstruments_.end();) {
            if (!instrumentExists(it->first,it->second.id)) it=closedInstruments_.erase(it);
            else ++it;
        }
        for (auto it = instruments_.begin(); it != instruments_.end();) {
            if (instrumentExists(it->pid, it->panel.id)) { ++it; continue; }
            if (activePanel_ == it->pid) { activePanel_ = -1; clearFocus(); }
            if (capturePanel_ == it->pid) { capturePanel_ = -1; panelDrag_ = PanelDrag::None; }
            it = instruments_.erase(it);
        }
    }
    if (instruments_.empty()) return;
    if (blocking()) {
        panelDrag_ = PanelDrag::None;
        capturePanel_ = -1;
        return;
    }
    for (auto& p : instruments_) {
        fitPanel(p,false);
        if (p.bounds.contains(in->mouse)) pointerPanel_ = p.pid;
    }
    if (in->pressed || in->middlePressed || in->rightPressed) {
        capturePanel_ = pointerPanel_;
        activePanel_ = pointerPanel_;
        if (activePanel_>=0) raisePanel(activePanel_);
    }
    if (capturePanel_>=0 || in->down || in->middleDown || in->rightDown || in->released) pointerPanel_ = capturePanel_;
    routed_ = pointerPanel_>=0;
    if (routed_) {
        in->mouse = {-10000,-10000};
        in->pressed = in->released = in->down = in->rightPressed = in->middlePressed = false;
        in->middleDown = in->rightDown = in->doubleClick = in->pinching = false;
        in->wheelX = in->wheelY = 0;
        in->pinchScale = 1;
        in->pinchPan = {};
    }
    if (activePanel_>=0 && (!in->cmd() || editingText())) {
        in->keys.clear();
        in->text.clear();
    }
}

void UI::drawInstruments() {
    if (routed_) *in = panelInput_;
    if (instruments_.empty()) return;
    const bool blocked = blocking();
    // Newly opened panels did not participate in routing this frame.
    const Input original = *in;
    const Input events = blocked ? Input{} : panelInput_;
    const float base = s;
    int reorder = -1;
    for (auto it=instruments_.begin(); it!=instruments_.end();) {
        auto& p = *it;
        drawingPanel_ = p.pid;
        closePanel_ = escapeConsumed_ = false;
        bool active = !blocked && activePanel_==p.pid;
        bool pointer = !blocked && pointerPanel_==p.pid;
        *in = pointer ? events : Input{};
        if (!pointer) {
            in->mouse = {-10000,-10000};
            // A field losing focus must still see the outside click.
            in->pressed = events.pressed;
        }
        if (active) {
            in->keys = events.keys;
            in->text = events.text;
            in->mods = events.mods;
        } else {
            in->keys.clear();
            in->text.clear();
        }
        bool escape = active && in->key(SDLK_ESCAPE) && !editingText();
        auto& r = p.bounds;
        float unit = std::min(base,r.w/270);
        auto handle = [&](){return Rect(r.r()-20*base,r.b()-20*base,20*base,20*base);};
        auto bar = [&](){return Rect(r.x,r.y,r.w-152*unit,46*base);};
        if (pointer && in->pressed) {
            panelStart_ = r;
            if (!p.collapsed && handle().contains(in->mouse)) panelDrag_ = PanelDrag::Resize;
            else if (bar().contains(in->mouse)) {
                if (in->doubleClick) p.collapsed = !p.collapsed;
                else panelDrag_ = PanelDrag::Move;
            }
        }
        if (pointer && panelDrag_!=PanelDrag::None) {
            Vec2 delta = in->mouse - in->pressPos;
            if (panelDrag_==PanelDrag::Move) {
                r.x = panelStart_.x + delta.x;
                r.y = panelStart_.y + delta.y;
            } else {
                float change = std::abs(delta.x) > std::abs(delta.y) ?
                    delta.x/p.panel.w : delta.y/(p.panel.h-46);
                p.zoom = (panelStart_.w/p.panel.w + change)/base;
            }
        }
        if (!p.collapsed) p.zoom += wheelSteps("title",bar())*.05f;
        fitPanel(p,false);
        modalSurface(*g,r,base,th);
        float emphasis = transition("active",active);
        if (emphasis>0) g->strokeRoundRect(r,16*base,std::max(1.f,base),withAlpha(th.accent,(int)(145*emphasis)));
        auto title = bar();
        g->text({r.x+16*unit,title.center().y},g->ellipsize(p.panel.title,16*unit,title.w-18*unit),16*unit,th.text,0);
        tooltip(title,tr("instrument.move"));
        auto action = [&](int n,const char* icon,const char* tip,bool selected=false) {
            Rect hit(r.r()-(10+35*n)*unit,title.center().y-16*unit,32*unit,32*unit);
            return iconButton(icon,hit,icon,"",selected,true,tr(tip));
        };
        if (action(4,"pin","instrument.pin",p.pinned)) { p.pinned=!p.pinned; reorder=p.pid; }
        if (action(3,"fit","instrument.reset")) { p.zoom=1; p.collapsed=false; }
        if (action(2,p.collapsed?"expand":"collapse",p.collapsed?"instrument.expand":"instrument.collapse"))
            p.collapsed=!p.collapsed;
        if (action(1,"close","ui.close")) closePanel_=true;
        if (!p.collapsed && r.h>46*base && !closePanel_) {
            if (pointer && panelDrag_!=PanelDrag::None) *in = Input{};
            s = base*p.zoom;
            Rect body(r.x+18*s,r.y+46*base+8*s,r.w-36*s,r.h-46*base-26*s);
            g->fillRect({body.x,r.y+46*base,body.w,std::max(1.f,s)},th.border);
            p.panel.draw(body);
            s = base;
            for (int k : {6,10,14})
                g->line({r.r()-k*base,r.b()-5*base},{r.r()-5*base,r.b()-k*base},base,th.textDim);
            tooltip(handle(),tr("instrument.resize"));
        }
        if (closePanel_ || (escape && !escapeConsumed_)) {
            if (activePanel_==p.pid) { activePanel_=-1; clearFocus(); }
            if (capturePanel_==p.pid) capturePanel_=-1;
            closedInstruments_.insert_or_assign(p.pid,std::move(p.panel));
            it = instruments_.erase(it);
        } else ++it;
    }
    drawingPanel_ = -1;
    if (reorder>=0) raisePanel(reorder);
    *in = original;
    if (!events.down && !events.middleDown && !events.rightDown) capturePanel_ = -1;
    if (!events.down) panelDrag_ = PanelDrag::None;
}
