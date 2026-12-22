// Windows AI-agent discovery and .cmd shim unwrapping.
// Run as: pv_agent_launch_test
#include "agent_launch.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>
#include <string>

static int failures = 0;
#define CHECK(e) do { if (!(e)) { std::printf("FAIL %s (line %d)\n", #e, __LINE__); ++failures; } } while (false)

namespace {

std::string normLower(std::string s) {
    for (char& c : s) {
        if (c == '/') c = '\\';
        c = (char)std::tolower((unsigned char)c);
    }
    return s;
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

}  // namespace

int main() {
    using namespace pv::agent_launch;

    // `where` lists the extensionless pnpm shim first; it must be skipped for
    // the sibling .cmd, while .ps1 stays unusable too.
    {
        std::vector<std::string> lines = {
            "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\codex",
            "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\codex.CMD",
            "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\codex.ps1",
            "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\claude",
            "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\claude.cmd",
            "D:\\Tools\\gemini.EXE",
            "INFO: Could not find files for the given pattern(s).",
        };
        auto found = chooseWindowsAgents(lines);
        CHECK(found["codex"] == "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\codex.CMD");
        CHECK(found["claude"] == "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\claude.cmd");
        CHECK(found["gemini"] == "D:\\Tools\\gemini.EXE");
    }
    // Only unusable shims: nothing is chosen, and PATH order wins between dirs.
    {
        auto none = chooseWindowsAgents({
            "C:\\A\\claude",
            "C:\\A\\claude.ps1",
            "C:\\A\\gemini.cmd",
            "C:\\B\\gemini.exe",
            "PATH=C:\\A;C:\\B",
        });
        CHECK(none.find("claude") == none.end());
        CHECK(none["gemini"] == "C:\\A\\gemini.cmd");
    }
    CHECK(isWindowsBatchPath("C:\\Tools\\codex.CMD"));
    CHECK(isWindowsBatchPath("C:\\Tools\\codex.bat"));
    CHECK(!isWindowsBatchPath("C:\\Tools\\codex.exe"));

    const std::string nodeInPath = "C:\\Program Files\\nodejs\\node.exe";
    std::set<std::string> virtualFiles = {
        "c:\\windows\\system32\\cmd.exe",
        "c:\\program files\\nodejs\\node.exe",
        "c:\\users\\test\\appdata\\local\\pnpm\\global\\v11\\abc\\node_modules\\@openai\\codex\\bin\\codex.js",
        "c:\\users\\test\\appdata\\local\\pnpm\\global\\v11\\abc\\node_modules\\pnpm\\pnpm.exe",
        "d:\\tools\\codex.exe",
    };
    auto exists = [&](const std::string& p) {
        return virtualFiles.count(normLower(p)) != 0;
    };
    const std::string pathVar = "\"C:\\Program Files\\nodejs\";C:\\Windows\\System32";

    const std::string pnpmShim =
        "@SETLOCAL\r\n"
        "@IF NOT DEFINED NODE_PATH (\r\n"
        "  @SET \"NODE_PATH=C:\\Users\\Test\\AppData\\Local\\pnpm\\store\\v11\\links\\@openai\\codex\\0.172.0\\node_modules;C:\\Users\\Test\\AppData\\Local\\pnpm\\global\\v11\\abc\\node_modules\\.pnpm\\node_modules\"\r\n"
        ") ELSE (\r\n"
        "  @SET \"NODE_PATH=C:\\Users\\Test\\AppData\\Local\\pnpm\\store\\v11\\links\\@openai\\codex\\0.172.0\\node_modules;C:\\Users\\Test\\AppData\\Local\\pnpm\\global\\v11\\abc\\node_modules\\.pnpm\\node_modules;%NODE_PATH%\"\r\n"
        ")\r\n"
        "@IF EXIST \"%~dp0\\node.exe\" (\r\n"
        "  \"%~dp0\\node.exe\"  \"%~dp0\\..\\global\\v11\\abc\\node_modules\\@openai\\codex\\bin\\codex.js\" %*\r\n"
        ") ELSE (\r\n"
        "  @SET PATHEXT=%PATHEXT:;.JS;=;%\r\n"
        "  node  \"%~dp0\\..\\global\\v11\\abc\\node_modules\\@openai\\codex\\bin\\codex.js\" %*\r\n"
        ")\r\n";
    const std::string pnpmShimPath = "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\codex.cmd";

    // No sibling node.exe: use node.exe from PATH, keep NODE_PATH, and resolve
    // the script relative to the shim without leaving `..` behind.
    {
        Command cmd;
        std::string err;
        CHECK(parseWindowsShim(pnpmShimPath, pnpmShim, pathVar, exists, cmd, &err));
        CHECK(cmd.program == nodeInPath);
        CHECK(cmd.args.size() == 1);
        CHECK(cmd.args.size() == 1 &&
              cmd.args[0] == "C:\\Users\\Test\\AppData\\Local\\pnpm\\global\\v11\\abc\\node_modules\\@openai\\codex\\bin\\codex.js");
        auto np = cmd.env.find("NODE_PATH");
        CHECK(np != cmd.env.end());
        CHECK(np != cmd.env.end() && np->second ==
              "C:\\Users\\Test\\AppData\\Local\\pnpm\\store\\v11\\links\\@openai\\codex\\0.172.0\\node_modules;"
              "C:\\Users\\Test\\AppData\\Local\\pnpm\\global\\v11\\abc\\node_modules\\.pnpm\\node_modules");
        CHECK(err.empty());
    }
    // A sibling node.exe wins over PATH, matching the shim's IF EXIST branch.
    {
        virtualFiles.insert("c:\\users\\test\\appdata\\local\\pnpm\\bin\\node.exe");
        Command cmd;
        CHECK(parseWindowsShim(pnpmShimPath, pnpmShim, pathVar, exists, cmd));
        CHECK(cmd.program == "C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\node.exe");
        CHECK(cmd.args.size() == 1 &&
              cmd.args[0] == "C:\\Users\\Test\\AppData\\Local\\pnpm\\global\\v11\\abc\\node_modules\\@openai\\codex\\bin\\codex.js");
        virtualFiles.erase("c:\\users\\test\\appdata\\local\\pnpm\\bin\\node.exe");
    }

    // npm cmd-shim template: `_prog` and `%dp0%`, invoked after `title ... &`.
    const std::string npmShim =
        "@ECHO off\r\n"
        "GOTO start\r\n"
        ":find_dp0\r\n"
        "SET dp0=%~dp0\r\n"
        "EXIT /b\r\n"
        ":start\r\n"
        "SETLOCAL\r\n"
        "CALL :find_dp0\r\n"
        "\r\n"
        "IF EXIST \"%dp0%\\node.exe\" (\r\n"
        "  SET \"_prog=%dp0%\\node.exe\"\r\n"
        ") ELSE (\r\n"
        "  SET \"_prog=node\"\r\n"
        "  SET PATHEXT=%PATHEXT:;.JS;=;%\r\n"
        ")\r\n"
        "\r\n"
        "endLocal & goto #_undefined_# 2>NUL || title %COMSPEC% & \"%_prog%\"  \"%dp0%\\node_modules\\@github\\copilot\\npm-loader.js\" %*\r\n";
    const std::string npmShimPath = "C:\\Users\\Test\\AppData\\Roaming\\npm\\copilot.cmd";
    {
        Command cmd;
        std::string err;
        CHECK(parseWindowsShim(npmShimPath, npmShim, pathVar, exists, cmd, &err));
        CHECK(cmd.program == nodeInPath);
        CHECK(cmd.args.size() == 1);
        CHECK(cmd.args.size() == 1 &&
              cmd.args[0] == "C:\\Users\\Test\\AppData\\Roaming\\npm\\node_modules\\@github\\copilot\\npm-loader.js");
        CHECK(cmd.env.empty());
    }
    {
        virtualFiles.insert("c:\\users\\test\\appdata\\roaming\\npm\\node.exe");
        Command cmd;
        CHECK(parseWindowsShim(npmShimPath, npmShim, pathVar, exists, cmd));
        CHECK(cmd.program == "C:\\Users\\Test\\AppData\\Roaming\\npm\\node.exe");
        virtualFiles.erase("c:\\users\\test\\appdata\\roaming\\npm\\node.exe");
    }

    // pnpm's own .cmd wrapper invokes a native executable relative to %~dp0.
    {
        const std::string nativeShim =
            "@SETLOCAL\r\n"
            "@\"%~dp0\\..\\global\\v11\\abc\\node_modules\\pnpm\\pnpm.exe\"  %*\r\n";
        Command cmd;
        CHECK(parseWindowsShim("C:\\Users\\Test\\AppData\\Local\\pnpm\\bin\\pnpm.cmd", nativeShim, "", exists, cmd));
        CHECK(cmd.program == "C:\\Users\\Test\\AppData\\Local\\pnpm\\global\\v11\\abc\\node_modules\\pnpm\\pnpm.exe");
        CHECK(cmd.args.empty());
    }

    // Extra node options before the script are preserved as prefix arguments.
    {
        const std::string optShim =
            "@SETLOCAL\r\n"
            "@IF EXIST \"%~dp0\\node.exe\" (\r\n"
            "  \"%~dp0\\node.exe\"  --optimize-for-size --max-semi-space-size=2 \"%~dp0\\..\\global\\v11\\abc\\node_modules\\@openai\\codex\\bin\\codex.js\" %*\r\n"
            ") ELSE (\r\n"
            "  node  --optimize-for-size --max-semi-space-size=2 \"%~dp0\\..\\global\\v11\\abc\\node_modules\\@openai\\codex\\bin\\codex.js\" %*\r\n"
            ")\r\n";
        Command cmd;
        CHECK(parseWindowsShim(pnpmShimPath, optShim, pathVar, exists, cmd));
        CHECK(cmd.program == nodeInPath);
        CHECK(cmd.args.size() == 3);
        CHECK(contains(cmd.args, "--optimize-for-size"));
        CHECK(contains(cmd.args, "--max-semi-space-size=2"));
        CHECK(contains(cmd.args, "C:\\Users\\Test\\AppData\\Local\\pnpm\\global\\v11\\abc\\node_modules\\@openai\\codex\\bin\\codex.js"));
    }

    // Unsupported or missing targets fail instead of falling back to cmd.exe
    // argument re-parsing.
    {
        Command cmd;
        std::string err;
        CHECK(!parseWindowsShim(pnpmShimPath, "@echo off\r\ncmd /c tool %*\r\n", pathVar, exists, cmd, &err));
        CHECK(!err.empty());
        CHECK(!parseWindowsShim(pnpmShimPath, "@echo off\r\n\"%~dp0\\missing.exe\" %*\r\n", pathVar, exists, cmd, &err));
        CHECK(!parseWindowsShim(pnpmShimPath, "@echo off\r\n\"%~dp0\\helper.cmd\" %*\r\n", pathVar, exists, cmd, &err));
        CHECK(!parseWindowsShim("C:\\Tools\\codex.exe", pnpmShim, pathVar, exists, cmd, &err));
    }

    if (failures) std::printf("FAILED: %d agent launch check(s)\n", failures);
    else std::printf("PASS: Windows agent selection and shim parsing\n");
    return failures ? 1 : 0;
}
