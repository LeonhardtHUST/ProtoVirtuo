#pragma once
#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace tek {
// Five unlabeled bezel keys, a push encoder and a Menu On/Off key.
// A pop-out edits only its highlight until the encoder is pressed.
struct Menu {
    using Strings = std::vector<std::string>;
    struct Row { std::string label, value; };
    std::array<Row,5> rows{};
    std::string page, last = "CH1", title, prompt, caption;
    Strings choices;
    int selected = -1, highlight = 0, key = -1, ticks = 0;
    bool push = false;
    void open(std::string name) {
        if (!page.empty()) last = page;
        page = name;
        choices.clear();
        selected = -1;
        key = -1;
        push = false;
        ticks = 0;
    }
    void begin(int option,int steps,bool press) {
        rows = {};
        title = page;
        prompt.clear();
        key = option;
        ticks = steps;
        push = press;
        if (!choices.empty()) {
            if (key>=0 && key!=selected) choices.clear();
            else highlight = std::clamp(highlight+ticks,0,int(choices.size())-1);
        }
    }
    bool button(int i,const std::string& label,const std::string& value = "") {
        rows[i] = {label,value};
        if (key!=i) return false;
        selected = i;
        choices.clear();
        return true;
    }
    int pick(int i,const std::string& label,const Strings& items,int current) {
        if (items.empty()) return -1;
        current = std::clamp(current,0,int(items.size())-1);
        rows[i] = {label,items[current]};
        if (key==i && (selected!=i || choices.empty())) {
            selected = i;
            choices = items;
            highlight = current;
            caption = label;
        } else if (selected==i && !choices.empty() && (push || key==i)) {
            choices.clear();
            push = false;
            return highlight;
        }
        return -1;
    }
    bool choose(int i,const std::string& label,const Strings& items,int& current) {
        int n = pick(i,label,items,current);
        if (n<0) return false;
        current = n;
        return true;
    }
    int adjust(int i,const std::string& label,const std::string& value) {
        button(i,label,value);
        return selected==i && choices.empty()?ticks:0;
    }
};
} // namespace tek
