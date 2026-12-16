# 上游功能移植方案

基线为 ProtoVirtuo `50a90ad`（含 SYB-500 与台式仪器），参考 designElectronics `9bed7d6`。保留本地工程格式、操作记录、撤销栈和双语界面。按下表的顺序集成，独立模块可并行开发。每批都能单独回退，已有工程不需要迁移。

| 批次 | 实现范围 | 验收条件 |
|---|---|---|
| 1 自动化与 MCP | 修复普通截图对 `--agent-cmd` 的处理。新增批量接线、自动整线 | 合成命令返回指定内容。旧单线接口兼容。批量失败不留线，整批可撤销，整理前后连接关系一致，真实 GUI 附着与重试正确 |
| 2 手动布线 | 独立点击布线、直角预览、折点编辑、取消、线段滑动、吸附、配色 | 保留选择、拖线、探针和 0 键适配；无极性轨不推断正负；正确处理撤销和保存 |
| 3 仿真规格 | 工具菜单和 AI 面板共用规格编辑器，支持波形预览、添加、删除、全局状态 | 未安装 AI 也能用。无效信号、越界输入不可写入。保存、重开、撤销与电路修改后结果正确 |
| 4 容差 | 按元件类别扫描，GUI 与 MCP 共用求值器，按需执行 | 报告范围、失败条件和无法判定状态。仿真不修改原设计。验证标称通过而边界失败、无变化轴和错误信号 |
| 5 聊天 | 底部跟随、回到最新、选区与复制、连续工具折叠、耗时和工具说明 | 用合成输出验证滚轮、复制、折叠和流式消息，中文及长文本不截断到无效字符 |

## 集成门禁

- 运行原生构建、领域自检、受影响的 CTest 和独立 MCP 回归，核对协议及撤销边界。
- 在隔离 Xvfb 上用 X11 和软件渲染验证中英文截图、真实输入与持久化。普通 GUI 另开进程验证 live MCP，记录测试使用的提交、命令、退出码、日志和 PNG。
- 共用界面在 Web 构建上核对浏览器行为，区分原生专属功能。记录未执行项与具体阻塞。
- 独立审查后复测修正项，更新 [上游差异清单](UPSTREAM_GAPS.md)。

## 使用与验证

- 从引脚开始点击走线，在空白处单击添加折点。Backspace 撤回上一个折点，Esc 取消草稿，点击另一引脚完成连接。Enter 或双击可以留下自由端。拖动中间直线段调整位置。快捷键见[差异清单](UPSTREAM_GAPS.md)。
- 在工具菜单打开仿真规格，选信号和检查类型，填写范围。预览只读，添加后规格随工程保存。电路变化后徽章重新计算标称状态。容差扫描由用户触发，改变工程或关闭窗口会停止当前扫描。
- 电阻、电容与直流电源按类别取值，最多检查含标称在内的 13 个工况。组内元件同向变化，不能覆盖任意独立偏差。当前实时模型对电感只使用固定串联电阻，未扫描电感量。示例与返回字段见 [MCP 容差说明](MCP.md#grouped-tolerance-scan)。
- 聊天上滚后暂停跟随，点击“最新”恢复。展开工具组可查看操作，选取消息文本后复制，底栏可复制整段对话。

### 回归命令

在仓库根目录运行，B 和 W 分别指向已配置的原生和 Web 构建目录，OUT 指向独立证据目录。原生配置启用 `CMAKE_EXPORT_COMPILE_COMMANDS`。按 [Headless GUI 工作流](HEADLESS_GUI_TESTING.md) 隔离数据目录，保留调用者 HOME。脚本自行创建独立 Xvfb 和浏览器环境。

```sh
cmake --build "$B"
"$B/ProtoVirtuo" --selftest
ctest --test-dir "$B" --output-on-failure
python3 -B tests/mcp_contract/run.py "$B"
python3 -B tests/mcp_resource_cases/cases.py "$B/ProtoVirtuo"
python3 -B tools/gui_smoke_headless.py --binary "$B/ProtoVirtuo" --out "$OUT/smoke"
python3 -B tests/mcp_contract/wiring_live.py "$B/ProtoVirtuo"
python3 -B tests/gui/route.py "$B/ProtoVirtuo" --out "$OUT"
python3 -B tests/gui/specs_chat.py "$B/ProtoVirtuo"
cmake --build "$W"
PV_WEB_BUILD="$W" PV_WEB_EVIDENCE="$OUT/web" bash tests/web_library/run.sh
```

`pv_spec_tolerances` 随 CTest 运行。验证 555 振荡器的标称通过与边界失败、可调电源、零容差、错误参数和悬空信号。原生聊天测试仅使用本地合成输出，验证中文、长文本、折叠、复制与历史位置。Web 测试用真实页面检查草稿、提交、手动规格与扫描，桌面代理和附着测试单列。

### 2026-12-16 验证记录

执行环境为 WSL2 Ubuntu，原生使用隔离的 Xvfb、SDL X11 软件渲染和 XTEST。当前工具目录没有提供 ego_browser，Web 使用仓库的 Headless Chromium/CDP。开发期间工作区有并行修改，以下结果按测试时的源码快照记录。

| 范围 | 结果 | 证据 |
|---|---|---|
| 原生领域与协议 | PASS | 首轮 CTest 19/19。后续整合时 18/19，整线检查遇到临时增加的路径点数字段。接口收敛后，固定源码重编，原生自检、命令事务、MCP 契约、工具发现、容差及 8 组资源回归均通过 |
| 原生界面与桥接 | PASS | 中英文规格截图、自定义命令、点击走线、滑动与撤销、批量接线及整线重试、规格保存重开、删除信号后徽章失效与撤销恢复、合成聊天复制与滚动 |
| Web | PASS | 存储单测 12/12，浏览器检查 47/47，包括点击走线、规格扫描和下载重开 |
| 外部服务与平台 | NOT_RUN | 未发起真实付费 AI 请求，未测原生 GPU、移动端与其他操作系统 |
