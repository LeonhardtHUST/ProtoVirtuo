// ProtoVirtuo — Windows agent discovery and batch-shim launching.
//
// `where codex` can return an extensionless pnpm/npm shell shim before `codex.cmd`.
// CreateProcess cannot run that file, so detection picks a Windows executable
// candidate instead. npm/pnpm `.cmd` shims are then unwrapped to the native
// executable (or node.exe + script) they wrap, so prompt text containing quotes,
// parentheses and newlines never gets re-parsed by cmd.exe.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace pv::agent_launch {

struct Command {
    std::string program;
    std::vector<std::string> args;             // prefix args before the user's args
    std::map<std::string, std::string> env;    // extra variables for the child
};

using FileExists = std::function<bool(const std::string&)>;

// Choose one executable per supported agent from `where` output lines.
// Extensionless files and PowerShell scripts are skipped; executable extensions
// (.exe, .cmd, .bat, .com) are accepted in the order the lines appear.
std::map<std::string, std::string> chooseWindowsAgents(const std::vector<std::string>& lines);

// True when the path names a .cmd or .bat script (case-insensitive).
bool isWindowsBatchPath(const std::string& path);

// Unwrap an npm/pnpm Windows command shim into a direct command.
// `pathVar` is the Windows PATH value used to locate node.exe when the shim
// falls back to bare `node`.
bool parseWindowsShim(const std::string& shimPath, const std::string& content,
                      const std::string& pathVar, const FileExists& fileExists,
                      Command& out, std::string* error = nullptr);

}  // namespace pv::agent_launch
