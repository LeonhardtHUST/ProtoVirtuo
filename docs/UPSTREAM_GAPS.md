# 与上游 designElectronics 的差异与遗留缺口

本仓库（ProtoVirtuo）从 [rORrEtboLt/designElectronics](https://github.com/rORrEtboLt/designElectronics) fork 而来。
本次比较固定为 [ProtoVirtuo `67bc98e`](https://github.com/LeonhardtHUST/ProtoVirtuo/commit/67bc98e) 与上游 `9bed7d6`，共同祖先为 `4d9cb37`。两侧独有提交分别为 369 和 33。用 `git rev-list --left-right --count 67bc98e...9bed7d6` 可复核。
`git merge-tree --write-tree --name-only 67bc98e 9bed7d6` 的首段列出 62 个冲突路径，其中 51 个在 src 下。后续本地开发未计入这个快照。移植时保留本仓的操作记录、资源格式、双语界面和 SYB-500 连接规则。

## 已移植（本仓 T 系列任务时期完成，无需再动）

个人零件库与 MCP 工具、MCP attach 到已开设计、电阻色环 + ngspice、标注图形/键鼠设置/图层栈、
图片/点文本/文本框/线宽、界面字号/引脚地址/许可、tooltip 换行与 Space 旋转、文字裁剪与图层槽位、
macOS-15 CI、Windows 复制 SDL 运行时 DLL。

## 已合入（2026-12）

| 内容 | 上游来源 | 落点 |
|---|---|---|
| `measure` 时序测量（示波器式） | `6dd6f19` | `src/probe.*`、MCP `measure` |
| `list_parts` 同义词/词边界/描述检索 | `8bc5c0c` | `src/mcp.cpp` |
| 无人机芯片数据 + LGA 封装 | `345ca49`（仅数据与几何） | `parts/drone_chips.txt`、`src/packages.*` |
| Android 编译检查 | `f94602f` | [Build](../.github/workflows/build.yml) 保留 Android，iOS 改为[本地构建](BUILDING.md#ios--ipados) |
| `look`：视图 PNG 图像通道 | `6dc6582` | `src/canvas.cpp`、`src/mcp.*`、`src/agent.cpp` |
| 活规格 specs（主体） | `6dd6f19`、`e768690` | `src/doc.*`、`src/probe.*`、`src/panels_ai.cpp`、MCP `add_spec`/`remove_spec`/`check_specs` |

附带修复：仓库自带 `examples/*.dez`（0.2.1 时代格式）在 0.9 加载器下报 `AMBIGUOUS_LEGACY_OVERRIDE`，
已按当前生成器重新导出为原生格式。

## 本次移植

[实施方案与回归入口](UPSTREAM_IMPLEMENTATION.md) 按依赖顺序列出五批功能。上游提交列表示参考实现，具体接口以本仓 [MCP 文档](MCP.md) 为准。

| 功能 | 上游参考 | 本仓行为 |
|---|---|---|
| 自动化和接线 | `6dc6582` | 普通截图采用指定的 `--agent-cmd`。MCP `connect` 支持整批校验和一次撤销，`tidy_wires` 默认保留手动折点，提交前检查连接关系 |
| 手动走线 | `25e7999`、`99fbe8f` | Shift+W 切换点击走线，支持直角折点、吸附和线段滑动。1–9 选色，Shift+0 选黑，0 保留视图适配。手选颜色优先，无极性电源轨不推断正负 |
| 规格编辑 | `e768690` | 工具菜单、AI 面板、画布徽章打开同一编辑器，可预览波形、增删工程规格、查看复检结果 |
| 容差 | `e768690` | GUI 与 MCP `check_specs` 共用分组扫描。标称值与边界结果分开，悬空信号报告测量错误 |
| AI 对话 | `6dd6f19`、`06622d2`、`4240137` | 上滚阅读、回到最新、选取和复制、多次工具调用折叠、用时及工具说明 |

### Fritzing 导入已完成

`0d0b690` 对应的解析、MESH 绘制、借用外观、入库、工程持久化和双语入口已落地。此前的[真实零件抽样报告](../tests/fritzing/real/report.md)记录 8/8 成功，详见[实现说明](FRITZING_IMPORT.md)。样本需要另行下载。

## 后续候选

- 布局操作后自动截图、聊天内嵌图片。当前仍显式调用 `look`，便于控制每次返回的图片数量。
- 无人机动力链仿真（`345ca49`）。芯片数据和封装已经移植，动力链模型还需单独验证。
- 演示录制器 `--demo`（`04822c1`）。现有回归继续使用截图、真实输入与文档断言。
- 可按平台逐项核对 `224db73` 的编译告警清理。上游发布、赞助和资金配置保留各自版本。
