#pragma once

#include "json.h"

namespace pv::mcp {

struct Skill {
    const char* name;
    const char* description;
    const char* body;
};

inline constexpr Skill skills[] = {
#include "agent_skills.inc"
};

inline Json promptList() {
    Json prompts = Json::array();
    for (const auto& skill : skills) {
        Json prompt = Json::object();
        prompt.set("name", skill.name);
        prompt.set("description", skill.description);
        Json task = Json::object();
        task.set("name", "task");
        task.set("description", "What would you like to do in ProtoVirtuo?");
        task.set("required", false);
        Json args = Json::array();
        args.push(task);
        prompt.set("arguments", args);
        prompts.push(prompt);
    }
    Json result = Json::object();
    result.set("prompts", prompts);
    return result;
}

inline Json getPrompt(const std::string& name, const std::string& task) {
    for (const auto& skill : skills) {
        if (name != skill.name) continue;
        Json content = Json::object();
        content.set("type", "text");
        std::string text = skill.body;
        if (!task.empty()) text += "\n\nUser request: " + task;
        content.set("text", std::move(text));
        Json message = Json::object();
        message.set("role", "user");
        message.set("content", content);
        Json messages = Json::array();
        messages.push(message);
        Json result = Json::object();
        result.set("description", skill.description);
        result.set("messages", messages);
        return result;
    }
    return {};
}

}  // namespace pv::mcp
