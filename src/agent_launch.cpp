#include "agent_launch.h"

#include <algorithm>
#include <cctype>

namespace pv::agent_launch {
namespace {

std::string lowerAscii(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

bool startsWithI(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && lowerAscii(s.substr(0, prefix.size())) == lowerAscii(prefix);
}

std::string baseName(const std::string& path) {
    size_t p = path.find_last_of("/\\");
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::string extensionLower(const std::string& path) {
    std::string base = baseName(path);
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos) return "";
    return lowerAscii(base.substr(dot));
}

bool hasDriveOrSep(const std::string& s) {
    return s.find('/') != std::string::npos || s.find('\\') != std::string::npos ||
           (s.size() >= 2 && std::isalpha((unsigned char)s[0]) && s[1] == ':');
}

std::string normalizePath(const std::string& raw) {
    std::string p = raw;
    for (char& c : p) if (c == '/') c = '\\';
    if (p.empty()) return p;
    bool unc = p.size() >= 2 && p[0] == '\\' && p[1] == '\\';
    std::string prefix;
    size_t i = 0;
    if (p.size() >= 2 && std::isalpha((unsigned char)p[0]) && p[1] == ':') {
        prefix = p.substr(0, 2);
        i = 2;
        if (i < p.size() && p[i] == '\\') { prefix += '\\'; i++; }
    } else if (unc) {
        i = 2;
        size_t serverStart = i;
        while (i < p.size() && p[i] != '\\') i++;
        std::string server = p.substr(serverStart, i - serverStart);
        if (i < p.size()) i++;
        size_t shareStart = i;
        while (i < p.size() && p[i] != '\\') i++;
        std::string share = p.substr(shareStart, i - shareStart);
        prefix = "\\\\" + server + "\\" + share;
        if (i < p.size()) { prefix += '\\'; i++; }
    } else if (p[0] == '\\') {
        prefix = "\\";
        i = 1;
    }
    std::vector<std::string> parts;
    std::string cur;
    for (; i <= p.size(); i++) {
        if (i == p.size() || p[i] == '\\') {
            if (!cur.empty()) {
                if (cur == ".") {
                } else if (cur == "..") {
                    if (!parts.empty()) parts.pop_back();
                } else {
                    parts.push_back(cur);
                }
                cur.clear();
            }
        } else {
            cur += p[i];
        }
    }
    std::string out = prefix;
    bool prefixEndsSep = !out.empty() && out.back() == '\\';
    for (size_t k = 0; k < parts.size(); k++) {
        if (k > 0) out += '\\';
        else if (!out.empty() && !prefixEndsSep) out += '\\';
        out += parts[k];
    }
    return out;
}

std::string directoryPrefix(const std::string& normalizedPath) {
    size_t p = normalizedPath.find_last_of('\\');
    if (p == std::string::npos) return "";
    return normalizedPath.substr(0, p + 1);
}

// Expands %~dp0, %dp0% and variables recorded from SET lines. Returns false if
// an unknown %NAME% reference remains.
bool expandToken(const std::string& token, const std::string& dp0,
                 const std::map<std::string, std::string>& vars, std::string& out) {
    out.clear();
    for (size_t i = 0; i < token.size();) {
        if (i + 5 <= token.size() && token[i] == '%' && token[i + 1] == '~' &&
            lowerAscii(token.substr(i + 2, 3)) == "dp0") {
            out += dp0;
            i += 5;
            continue;
        }
        if (token[i] == '%') {
            size_t j = token.find('%', i + 1);
            if (j != std::string::npos) {
                std::string name = lowerAscii(token.substr(i + 1, j - i - 1));
                if (name == "dp0") {
                    out += dp0;
                    i = j + 1;
                    continue;
                }
                auto it = vars.find(name);
                if (it != vars.end()) {
                    out += it->second;
                    i = j + 1;
                    continue;
                }
                return false;
            }
        }
        out += token[i++];
    }
    return true;
}

std::vector<std::string> splitAmpersand(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    for (char c : line) {
        if (c == '"') quoted = !quoted;
        if (c == '&' && !quoted) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

std::vector<std::string> tokenizeCmd(const std::string& raw) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && (unsigned char)raw[i] <= ' ') i++;
        if (i >= raw.size()) break;
        if (out.empty() && raw[i] == '@') { i++; continue; }
        std::string token;
        if (raw[i] == '"') {
            i++;
            while (i < raw.size() && raw[i] != '"') token += raw[i++];
            if (i < raw.size()) i++;
        } else {
            while (i < raw.size() && (unsigned char)raw[i] > ' ') token += raw[i++];
        }
        out.push_back(token);
    }
    if (!out.empty() && lowerAscii(out.front()) == "call") out.erase(out.begin());
    return out;
}

void splitLines(const std::string& content, std::vector<std::string>& lines) {
    size_t a = 0;
    while (a <= content.size()) {
        size_t e = content.find('\n', a);
        if (e == std::string::npos) e = content.size();
        std::string line = content.substr(a, e - a);
        while (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        if (e == content.size()) break;
        a = e + 1;
    }
}

std::string setValue(const std::string& line, const std::string& name) {
    std::string t = trim(line);
    while (!t.empty() && t.front() == '@') t.erase(t.begin());
    t = trim(t);
    if (!startsWithI(t, "set")) return "";
    t = trim(t.substr(3));
    if (startsWithI(t, "\"" + name + "=")) {
        std::string v = t.substr(name.size() + 2);
        size_t q = v.find('"');
        if (q != std::string::npos) v = v.substr(0, q);
        return trim(v);
    }
    if (startsWithI(t, name + "=")) return trim(t.substr(name.size() + 1));
    return "";
}

bool parseNodePath(const std::vector<std::string>& lines, const std::string& dp0,
                   std::string& nodePath) {
    for (const auto& line : lines) {
        std::string value = setValue(line, "NODE_PATH");
        if (value.empty()) continue;
        std::vector<std::string> parts;
        size_t a = 0;
        while (a <= value.size()) {
            size_t e = value.find(';', a);
            if (e == std::string::npos) e = value.size();
            std::string part = trim(value.substr(a, e - a));
            if (part.size() >= 2 && part.front() == '"' && part.back() == '"') part = part.substr(1, part.size() - 2);
            a = e + 1;
            if (part.empty() || lowerAscii(part) == "%node_path%") continue;
            std::string expanded;
            if (expandToken(part, dp0, {}, expanded)) {
                if (hasDriveOrSep(expanded)) expanded = normalizePath(expanded);
                parts.push_back(expanded);
            } else {
                parts.push_back(part);
            }
        }
        if (!parts.empty()) {
            std::string joined;
            for (size_t i = 0; i < parts.size(); i++) {
                if (i) joined += ';';
                joined += parts[i];
            }
            nodePath = joined;
            return true;
        }
    }
    return false;
}

bool findOnPath(const std::string& exeName, const std::string& pathVar,
                const FileExists& fileExists, std::string& found) {
    size_t a = 0;
    while (a <= pathVar.size()) {
        size_t e = pathVar.find(';', a);
        if (e == std::string::npos) e = pathVar.size();
        std::string dir = trim(pathVar.substr(a, e - a));
        a = e + 1;
        if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
        if (dir.empty()) continue;
        if (!hasDriveOrSep(dir)) continue;
        std::string candidate = normalizePath(dir);
        if (!candidate.empty() && candidate.back() != '\\') candidate += '\\';
        candidate += exeName;
        if (fileExists && fileExists(candidate)) {
            found = candidate;
            return true;
        }
    }
    return false;
}

bool resolveProgram(const std::string& expandedToken, const std::string& dp0,
                    const std::string& pathVar, const FileExists& fileExists,
                    std::string& program, std::string& error) {
    std::string token = expandedToken;
    if (token.size() >= 2 && token.front() == '"' && token.back() == '"') token = token.substr(1, token.size() - 2);
    if (token.empty()) { error = "empty command"; return false; }
    std::string lname = lowerAscii(baseName(token));
    bool pathish = hasDriveOrSep(token);
    if (!pathish && (lname == "node" || lname == "node.exe" || lname == "node.com")) {
        if (!dp0.empty()) {
            std::string sibling = normalizePath(dp0 + "node.exe");
            if (fileExists && fileExists(sibling)) { program = sibling; return true; }
        }
        if (findOnPath("node.exe", pathVar, fileExists, program)) return true;
        error = "node.exe was not found in PATH";
        return false;
    }
    std::string normalized = pathish ? normalizePath(token) : token;
    std::string ext = extensionLower(normalized);
    if (ext == ".cmd" || ext == ".bat") {
        error = "nested command shim";
        return false;
    }
    if (ext == ".exe" || ext == ".com") {
        if (!fileExists || fileExists(normalized)) { program = normalized; return true; }
        error = "executable not found: " + normalized;
        return false;
    }
    error = "unsupported shim target: " + normalized;
    return false;
}

}  // namespace

std::map<std::string, std::string> chooseWindowsAgents(const std::vector<std::string>& lines) {
    std::map<std::string, std::string> found;
    for (const auto& raw : lines) {
        std::string line = trim(raw);
        if (line.empty() || startsWithI(line, "INFO:")) continue;
        if (line.rfind("PATH=", 0) == 0) continue;
        std::string base = lowerAscii(baseName(line));
        for (const char* id : {"claude", "codex", "gemini"}) {
            std::string key = id;
            if (found.count(key)) continue;
            if (base == key) continue;  // extensionless pnpm/npm shell shim
            if (base == key + ".exe" || base == key + ".cmd" || base == key + ".bat" || base == key + ".com") {
                found[key] = line;
            }
        }
    }
    return found;
}

bool isWindowsBatchPath(const std::string& path) {
    std::string ext = extensionLower(path);
    return ext == ".cmd" || ext == ".bat";
}

bool parseWindowsShim(const std::string& shimPath, const std::string& content,
                      const std::string& pathVar, const FileExists& fileExists,
                      Command& out, std::string* error) {
    out = Command{};
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (!isWindowsBatchPath(shimPath)) return fail("not a Windows batch shim");
    std::string normalizedShim = normalizePath(shimPath);
    std::string dp0 = directoryPrefix(normalizedShim);

    std::vector<std::string> lines;
    splitLines(content, lines);

    std::vector<std::string> progValues;
    for (const auto& line : lines) {
        std::string prog = setValue(line, "_prog");
        if (!prog.empty()) progValues.push_back(prog);
    }

    std::map<std::string, std::string> vars;
    std::string nodePath;
    if (parseNodePath(lines, dp0, nodePath)) out.env["NODE_PATH"] = nodePath;

    for (const auto& rawLine : lines) {
        std::string line = trim(rawLine);
        while (!line.empty() && line.front() == '@') line = trim(line.substr(1));
        if (line.empty()) continue;
        if (startsWithI(line, "rem ") || startsWithI(line, "rem\t") || line.rfind("::", 0) == 0) continue;
        if (line.find("%*") == std::string::npos) continue;
        for (const auto& segment : splitAmpersand(line)) {
            std::vector<std::string> tokens = tokenizeCmd(segment);
            if (tokens.empty()) continue;
            size_t star = tokens.size();
            for (size_t i = 0; i < tokens.size(); i++) {
                if (tokens[i] == "%*") { star = i; break; }
            }
            if (star == size_t(-1) || star < 1) continue;
            // "%*" must be its own token for a recognizable invocation line.
            if (star == tokens.size()) continue;
            if (star < 1) continue;
            std::string program;
            auto tryProgramToken = [&](const std::string& rawToken, const std::vector<std::string>& candidates) -> bool {
                std::vector<std::string> tokensToTry;
                if (lowerAscii(rawToken) == "%_prog%") tokensToTry = candidates;
                else tokensToTry.push_back(rawToken);
                for (const auto& candidate : tokensToTry) {
                    std::string expanded;
                    if (!expandToken(candidate, dp0, vars, expanded)) continue;
                    std::string resolved;
                    std::string why;
                    if (!resolveProgram(expanded, dp0, pathVar, fileExists, resolved, why)) continue;
                    program = resolved;
                    return true;
                }
                return false;
            };
            if (!tryProgramToken(tokens[0], progValues)) continue;
            std::vector<std::string> args;
            bool argsOk = true;
            for (size_t i = 1; i < star; i++) {
                std::string expanded;
                if (!expandToken(tokens[i], dp0, vars, expanded)) { argsOk = false; break; }
                std::string lowerTok = lowerAscii(tokens[i]);
                bool pathToken = hasDriveOrSep(expanded) ||
                                 lowerTok.find("%~dp0") != std::string::npos ||
                                 lowerTok.find("%dp0%") != std::string::npos;
                if (pathToken && expanded.find_first_of("\"/\\") != std::string::npos) {
                    if (expanded.empty() || expanded[0] != '-') expanded = normalizePath(expanded);
                }
                args.push_back(expanded);
            }
            if (!argsOk) continue;
            out.program = program;
            out.args = std::move(args);
            return true;
        }
    }
    return fail("no recognizable node or executable target in shim");
}

}  // namespace pv::agent_launch
