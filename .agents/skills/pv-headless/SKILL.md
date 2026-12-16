---
name: pv-headless
description: 验收 ProtoVirtuo SDL3 窗口、资源管理、文件对话框、GUI/live MCP 和 Web/WASM 改动。用于真实渲染、交互及持久化测试，区分截图、模拟桥和实际附着。
---

# Headless 验收

先按 [领域验证](../pv-verify/SKILL.md) 完成相关回归。对照 [环境和断言说明](../../../docs/HEADLESS_GUI_TESTING.md) 与当前 runner，按影响选择以下步骤。默认无需 WSLg、桌面窗口或人工点击。用户要求有头调试或原生输入法、平台对话框、GPU 需要专项验证时，单列目的、环境和结果。

## SDL3 渲染和交互

在仓库根目录设置 `exe` 为本次构建的 ProtoVirtuo 绝对路径。每次使用独立进程与输出目录，固定窗口、DPI、字体、语言、动画条件和合成工程。确认 Xvfb 内实际为 `SDL_VIDEO_DRIVER=x11`、`SDL_RENDER_DRIVER=software`。

```bash
run=$(mktemp -d /tmp/pv-gui.XXXXXXXX)
python3 -B tools/gui_smoke_headless.py --preflight
python3 -B tools/gui_smoke_headless.py --binary "$exe" --out "$run/render"
env -u PV_DOCUMENT_OPERATIONS_DIR PV_TEST_BINARY="$exe" PV_TEST_OUT="$run/gui" bash tests/gui/run.sh
```

- 预检只查环境。核对本次新 PNG、尺寸、日志、字体和关键区域，截图失败可能返回零。手工组合 `--screenshot`、`--frames`、`--sheet settings`、`--events` 前先核对 src/main.cpp。
- [交互套件](../../../tests/gui/run.sh) 使用 X11 真实输入。按当前场景名用 PV_TEST_ONLY 缩小范围，确认实际执行了目标场景。核对可见状态和文档结果，按影响覆盖导入失败、冲突、catalog 与 assembly bundle、接线及撤销。缺少目标路径时补场景。退出码 2 表示受阻。
- 异步操作以可观察的就绪、保存或重载状态为准，设明确超时。保留日志和失败帧并记录复现操作。

## GUI 与 MCP 联动

`--screenshot` 开启 scratchSession。另开普通 GUI，清除继承的操作记录目录，让 GUI 使用测试数据根。隔离 live 目录并核对目标实例、操作结果和撤销后的文档。以下 [真实附着测试](../../../tests/mcp_contract/live_parity.py) 自行启动 GUI 和代理。

```bash
env -u PV_DOCUMENT_OPERATIONS_DIR xvfb-run -a -s '-screen 0 1440x960x24 -dpi 96 -nolisten tcp' \
  python3 -B tests/mcp_contract/live_parity.py "$exe" --undo
```

`tests/mcp_attach_test.py` 只覆盖 fake bridge。对新增操作补充回读，写入结果未知时先查状态或回执。

## Web/WASM

先读 DSH 的 ego_browser 插件说明，核实当前工具具备 Headless 会话、导航、交互、截图和持久化验证能力。能力不足时记录具体缺口，使用 [Chromium runner](../../../tests/web_library/run.sh)。若目标分支缺少 runner，将其纳入实施。

- 只测存储状态机可运行 `node tests/web_library/unit/loader_store_unit.mjs`。包装脚本即使传入 --unit 也会先查构建产物。
- 按 [Pages 构建](../../../.github/workflows/pages.yml) 准备独立的 `web` 目录，确认 ProtoVirtuo.js、.wasm、.data 来自本次构建。使用 Node 22+ 和 Chromium，显式覆盖跨工作树共享的默认路径。

```bash
run=$(mktemp -d /tmp/pv-web.XXXXXXXX)
PV_WEB_BUILD="${web:?set Web build directory}" PV_WEB_EVIDENCE="$run/web" \
  bash tests/web_library/run.sh --browser
```

检查实际页面、canvas 截图、操作结果及刷新后的数据。现有持久化场景只覆盖其断言，其他页面交互需另测。失败时保存可用的 trace，缺少 trace 时记录操作序列和能力限制。
