# WSL2 Ubuntu Headless GUI 工作流

需求 R9，验收 A19。默认执行环境为 WSL2 Ubuntu。预检通过仅代表当前环境具备运行条件，不代表任何 GUI 用例通过。

## 1. 执行路线

| 对象 | 默认路径 | 实际验证范围 |
| --- | --- | --- |
| 原生 SDL3 | Xvfb + `SDL_VIDEO_DRIVER=x11` + `SDL_RENDER_DRIVER=software` | 真实窗口、渲染、事件分发、画布和设置界面 |
| 原生 GUI/live MCP | 同一隔离 Xvfb 中启动普通 GUI，再显式附着该实例 | GUI 主线程队列、目标绑定、文档变化、取消/超时/恢复 |
| Web/WASM | DSH 的 ego_browser 插件，运行时确认 Headless | 页面交互、canvas、导入导出、刷新及存储行为 |
| Web 备用路径 | 项目配置的 Headless Chromium/Playwright | ego_browser 缺少所需能力时执行同一行为断言 |
| 纯模型/协议 | 现有 `--selftest`、stdio MCP、fake bridge | 各自的领域和协议行为，单独记录证据 |

默认测试不需要在 Windows 桌面弹出应用。Headless 结果与硬件 GPU、原生输入法、系统文件关联、平台文件对话框的专项验证分别报告。原生 SDL 的场景由原生入口验证，Web 的场景由 Web 入口验证。

## 2. T00：环境和可重复基线

在 WSL2 Ubuntu 核实 `uname -r`、`/etc/os-release`、实际二进制、SDL3/SDL3_ttf 版本、X11 backend、字体和项目构建依赖。保留现有构建依赖准备方式，参照仓库 `docs/BUILDING.md` 和 `.github/workflows/build.yml`；Xvfb 是附加测试运行依赖。

目标环境缺少 Xvfb 时，可按该会话的系统包安装权限准备：

```bash
sudo apt-get update
sudo apt-get install -y xvfb xauth
```

字体优先使用项目随构建携带的字体。中文回退字体需要固定字体文件及版本；确需系统字体时在环境清单记录包版本和实际字体路径。X11 backend 缺失时补齐构建依赖并重新配置 SDL，保留 configure 输出。仅安装 Xvfb 不会改变已经编译好的 SDL backend。

仓库根部的 [AGENTS.md](../AGENTS.md) 定义默认规则。[渲染 runner](../tools/gui_smoke_headless.py) 只覆盖截图 smoke，不能替代实际交互和 live MCP 用例。

## 3. 已有入口与渲染 smoke runner

已核实基线 `src/main.cpp` 支持 `--screenshot`、`--frames`、`--view`、`--sheet settings`、`--lang`、`--font-size`、`--size` 和 `--events`。本包 runner 使用这些实际入口，运行面包板默认画面、示意图、PCB 与中文设置页四个渲染用例。

在仓库根目录执行；改名后以实际产物路径替换 `--binary`：

```bash
python3 tools/gui_smoke_headless.py --preflight
python3 tools/gui_smoke_headless.py --binary ./build/designElectronics --out ./artifacts/gui-headless
```

runner 使用 Python 标准库，每次创建新的输出目录和进程组；为每个用例配置专属 XDG/legacy/PV_DATA_DIR 目录，清除继承的 PV_* 路径 override，清除继承的显示目标，由 `xvfb-run -a` 分配独立 X 显示。固定 Xvfb 屏幕 1600×1000×24、96 DPI、应用窗口 1280×800、语言和字号；每例 45 秒 deadline，超时后关闭本次创建的进程组并留下日志；SIGINT/SIGTERM 转为 cancelled，回收本次进程组并以非零状态退出。SIGKILL/宿主崩溃需要 Harness 外层按资源记录回收。

基线的截图保存失败分支会打印 `FAILED`，仍可能返回 `SDL_APP_SUCCESS`。runner 因此要求退出码为零、日志无截图失败与 TTF_Init/字体缺失错误、新 PNG 的签名/块 CRC/IHDR/IEND 完整且尺寸正确。它输出 `render_smoke_passed`，UI 交互与视觉内容审查保持 `not_run`，交接报告按这个范围引用。T01/主智能体应将截图失败返回非零退出码列入最小 Harness 接入修正。

结果目录包含每例 stdout/stderr/Xvfb 日志、PNG、环境及执行命令清单。程序实际生效的 AppRoot/DataRoot、renderer/backend 日志需要 T00 核实；未知字段保持 `not_reported`，环境变量记录标作 requested。示例帧数适用于静态渲染 smoke，异步资源导入和持久化应等待业务就绪条件。

## 4. 原生交互与真实 live 桥

T13/T17 复用既有 `--events` 的事件分发，格式以源码解析器为准，例如 `frame:d:x:y,frame:u:x:y`。针对固定布局维护真实点击/键盘序列、可观察结果和前后状态断言。坐标与字号/DPI/视口一起版本化；布局变更先检查目标是否正确命中。直接 `--sheet settings` 证明设置页可渲染，点击打开与后续操作需要单独交互用例。

新增最小测试接口由主智能体和对应 owner 接入：首帧/指定 UI 状态就绪、受控事件输入、截图与领域快照、正常退出。接口放在测试构建或显式测试模式，复用生产事件和领域路径。需要的数据可从现有入口取得时直接复用；这批能力在当前基线中仅部分存在，任务状态保持 planned。

普通 GUI/live 桥用例另起应用，**不使用截图模式作为可发现 live 实例**：当前 screenshot 设置 scratchSession，Agent 桥不会发布该会话。默认欢迎页同样不发布设计桥，现有 `--load-example` 未清除 startScreen。使用有效 `.dez` fixture 作为位置参数进入设计页，保留 fixture 副本。流程为启动普通 GUI → 在独立 live 目录发现记录 → 校验本次 PID/实例/文档身份 → 连接 → 等待实际提交 → 从文档及 GUI 同时验证 → 正常退出并回收。token 仅用于进程间连接，不写入产物。fake bridge 保留在协议层。

长驻会话等待就绪事件或有界轮询；取消/超时通过短测试 hook 注入。固定长 sleep、全局 `pkill`、复用用户已打开文档和仅观察进程存活的做法均不进入验收流程。

## 5. Web：ego_browser 优先

用户已说明 DSH 提供 ego_browser 插件。T00/T16 读取当前安装插件的说明与工具列表，记录实际版本、工具名、参数和支持范围。计划不预设 `ego_browser.*` 的具体 API，也不预设插件已经提供 Headless 开关。

| 需要核实的能力 | 使用规则 |
| --- | --- |
| Headless 会话与独立 context/profile | 从实际配置、会话回执或日志确认；复用专属测试 context |
| 导航、输入、点击、canvas 事件、截图 | 按插件实际 API 调用；canvas 内容同时使用状态/图像断言 |
| 上传、下载、浏览器存储和页面重载 | 测试资源库、两个 bundle、导入失败、下载文件重载与刷新持久化 |
| console/pageerror/trace | 能力可用时保留失败 trace；缺少 trace 时保留操作序列、截图、错误和响应 |
| viewport、locale、deviceScaleFactor、超时 | 显式固定可配置项，无法固定的项写入比较限制 |

插件只支持有头会话或缺少关键能力时，记录能力检查结果，转入仓库已经配置的 Headless 浏览器 runner。若备用 runner 尚未落地，T16 将其作为必要子交付；环境受限时将对应测试标 `BLOCKED`，不计入通过率。默认不自动启动 Windows 可见浏览器。Playwright 作为备用实现时显式使用 `headless: true`、有界 action/navigation timeout、隔离 context 和失败证据策略。

测试针对本地构建的 Web 产物运行，固定 origin；等待 WASM 和持久库加载完成。测试前使用新的 context；“刷新恢复”用例在同一 context 中完成写入、等待持久化确认、reload、读取断言。双 tab 冲突测试同 context/同 origin；跨用例隔离清理在用例结束后执行，避免刷新前清理存储导致伪失败。

## 6. 验收与职责

| 任务 | 新增交付 |
| --- | --- |
| T00 | AGENTS.md、Headless runner、实际 WSL2 环境清单、四个旧版渲染基线、ego_browser 能力记录 |
| T01 | 测试入口/就绪/退出契约；修复截图失败退出状态的共享入口接入 |
| T13 | 设置、资源导入导出、冲突提示、bundle 捕获/插入的原生 UI 事件用例 |
| T14C | Xvfb 普通 GUI + live MCP 的目标绑定、队列、错误与恢复证据 |
| T16 | ego_browser 优先的 Web Headless 用例；必要时建立备用浏览器 runner |
| T17 | 公共 Harness、独立 GUI/业务断言、截图复核、进程回收、A19 汇总；runner 可在 T00 后分阶段落地 |
| T19 | A19 门禁；实际 WSL2 证据和其他平台未验证项分别列示 |

A19 必需覆盖：Headless 启动、三视图与设置、真实交互、失败路径、普通 GUI/live 桥、两次 assembly 插入与撤销、Web 导入导出/刷新，以及环境隔离和超时回收。只运行受改动影响的用例；发布阶段执行完整必需集合。跨操作系统截图使用各自基线，禁止通过扩大容差或重录 golden 隐藏行为回归。

## 7. 依据

- 仓库 [CLI/截图/事件循环](../src/main.cpp)、[SDL 窗口与渲染](../src/app.cpp)、[字体加载与错误日志](../src/gfx.cpp)、[Agent 桥](../src/agent.cpp)。
- SDL3 官方：[SDL_VIDEO_DRIVER](https://wiki.libsdl.org/SDL3/SDL_HINT_VIDEO_DRIVER)、[SDL_RENDER_DRIVER](https://wiki.libsdl.org/SDL3/SDL_HINT_RENDER_DRIVER)、[SDL_GetPrefPath](https://wiki.libsdl.org/SDL3/SDL_GetPrefPath)。
- Ubuntu [xvfb-run 手册](https://manpages.ubuntu.com/manpages/tenacious/man1/xvfb-run.1.html)。
- Playwright [执行配置与 Headless/截图/trace](https://playwright.dev/docs/test-use-options)，仅用于备用路径设计。
- ego_browser 可用性依据用户本轮说明；具体能力以目标 DSH 实际检查结果为准。

## Deterministic file-chooser seam

Native file choosers cannot be driven in the headless suite. `src/app.cpp` therefore
honours two test-only environment variables: `PV_TEST_OPEN_PATH` (open/import/image
dialogs return this path immediately) and `PV_TEST_SAVE_PATH` (save dialogs return it).
They are unset in normal runs and let the suite exercise the real menu path plus parser,
placement and autosave without a portal; `tests/gui` scenario `s11` uses it with the
synthetic `tests/fixtures/gui/synthetic-demo.fzpz`.
