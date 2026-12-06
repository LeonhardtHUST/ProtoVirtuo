# ProtoVirtuo：Agent 工作规则

本文件供放入仓库根目录，适用于本仓库及子目录。工作流修订：2026-12-03。目标执行环境为 **WSL2 Ubuntu**。合并已有 AGENTS.md 时保留项目其他有效规则，并将本节作为 GUI 测试的默认要求。

## 默认 GUI 验证方式

- 所有涉及界面、布局、交互、渲染、资源管理、文件对话框或 GUI/live MCP 联动的改动，默认执行 **Headless GUI 测试**。
- 原生 SDL3 桌面程序：使用独立 Xvfb 显示，设置 `SDL_VIDEO_DRIVER=x11`、`SDL_RENDER_DRIVER=software`，创建真实窗口并执行实际渲染和事件循环。每次测试使用独立进程与数据目录。
- Web/WASM：优先使用 DSH 提供的 **ego_browser** 插件。先读取当前插件说明和实际工具能力，确认浏览器会话为 Headless，再执行导航、交互、截图和持久化验证。工具名、参数及支持能力以当前运行时为准。
- ego_browser 缺少必要 Headless 或自动化能力时，记录能力缺口，使用项目已配置的 Headless Chromium/Playwright runner。该 runner 尚未配置时，将其纳入对应任务实施；环境依赖受限时报告具体阻塞，继续其他验证。
- 默认自动化流程独立于 WSLg、Windows 桌面窗口和人工点击。用户明确要求有头调试，或确有原生对话框、输入法、GPU/平台集成的专门验证需求时，单独记录有头测试的目的、结果与环境。

## 测试层次与完成条件

1. 领域层：运行受影响的模型、自检、资源校验、连接图与仿真测试。
2. 渲染层：运行真实 SDL GUI 的 Headless 截图，核对 PNG、尺寸、字体与关键界面；Web 使用实际页面截图。
3. 交互层：经真实 UI 事件操作目标控件，断言用户可见状态与领域结果；覆盖导入失败、冲突、两类 bundle、接线、撤销等受影响路径。
4. 桥接层：需要 GUI/live MCP 时，启动普通 GUI 会话并让 MCP 附着到这一隔离实例，验证目标绑定与最终文档状态。

`--selftest`、独立 `--mcp` 和 fake bridge 的结果分别归入对应测试层。`SDL_VIDEO_DRIVER=dummy` 只用于适合的非显示测试。渲染截图的通过范围限于所验证的帧和断言；完整 GUI 功能验收同时需要交互与状态证据。

当前程序已有 `--screenshot`、`--frames`、`--sheet settings`、`--events` 等入口；逐项核对目标提交的实际支持情况后使用。当前基线的截图失败路径可能仍返回零退出码，必须同时检查新生成的 PNG 与输出日志。截图模式启用 scratchSession，live MCP 测试需另开普通 GUI 进程。

## 隔离、资源与证据

- 通过命令级环境变量设置测试专用 XDG 数据/配置/缓存目录，以及实际支持的 DataRoot、history、parts、live overrides；保留调用者的 `HOME`。首次运行核对实际读写目录。
- 每个 worker 独立 worktree、build 目录、Xvfb 显示、浏览器 context/profile、端口与输出目录。资源归属记录到任务；超时和退出时仅回收本次测试创建的进程。
- 固定视口、DPI、语言、字体、fixture、动画/时间条件；异步加载与保存等待可观察的就绪条件，并设置明确 deadline。
- 保存 commit、命令、退出码、实际执行环境、截图、日志、断言结果和失败诊断。浏览器支持 trace 时保存失败 trace，否则记录可复现的操作序列及能力限制。
- MCP token、浏览器凭证和个人数据不进入截图、日志或测试夹具。使用合成工程及独立测试资源。
- `PASS`、`FAIL`、`BLOCKED`、`NOT_RUN` 分开报告。缺少显示器按 Headless 路径处理；缺少依赖按具体阻塞记录。Linux 或容器执行记录标明实际环境，WSL2 结果使用真实 WSL2 运行证据。

## 任务工作流

读取 AGENTS.md 和任务卡 → 确认文件所有权与验收范围 → 实现 → 领域回归 → 受影响的 Headless 渲染/交互/桥接验证 → 独立审查 → 主智能体集成。

T00 建立 Headless 基线及安装本文件；T13 维护真实 UI 交互用例；T16 负责 ego_browser 优先的 Web 验证；T17 维护公共 Harness 与独立断言；主智能体负责共享入口和最终门禁。具体实施、已有命令与拟议能力见 [Headless GUI 工作流](docs/HEADLESS_GUI_TESTING.md)。
