# 与上游 designElectronics 的差异与遗留缺口

本仓库（ProtoVirtuo）从 [rORrEtboLt/designElectronics](https://github.com/rORrEtboLt/designElectronics) fork 而来。
两边在共同祖先 `4d9cb37` 之后各自演进：上游继续到 0.3.x（31 个提交），本仓演进到 0.9.x（T00–T19 计划，261 个提交）。
整树 merge 不可行（`git merge-tree` 探测 130 个冲突文件），因此按「已移植 / 已合入 / 仍缺」三类处理。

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
| iOS/Android 编译检查 | `f94602f`（仅 CI） | `.github/workflows/build.yml` |
| `look`：视图 PNG 图像通道 | `6dc6582` | `src/canvas.cpp`、`src/mcp.*`、`src/agent.cpp` |
| 活规格 specs（主体） | `6dd6f19`、`e768690` | `src/doc.*`、`src/probe.*`、`src/panels_ai.cpp`、MCP `add_spec`/`remove_spec`/`check_specs` |

附带修复：仓库自带 `examples/*.dez`（0.2.1 时代格式）在 0.9 加载器下报 `AMBIGUOUS_LEGACY_OVERRIDE`，
已按当前生成器重新导出为原生格式。

## 仍缺（按建议顺序）

### 1. Fritzing `.fzpz` 导入（上游 `0d0b690`，2151 行）— **已实现**（解析器、派生资源、导入器与入库；真实零件抽样进行中）

社区零件库价值最大的缺口。**可行性与落地方案已出：[FRITZING_IMPORT.md](FRITZING_IMPORT.md)**（推荐把「借用外观」实现为文档内派生组件资源，MESH 图元，`.dez` 读取 4–5 / 按内容写 4/5）。需要：

- `Prim::Kind` 增加 `MESH`（`gfx.cpp` 三角形填充、canvas/export 绘制、doc 序列化）；
- `PartSkin`（外观借用）：`partlib.h` 注册表 + `skinToJson`/`skinFromJson` + `.dez` 持久化 + `PartInst::skin`；
- `src/fritzing.{h,cpp}` 解析器（zip + SVG → Prim，含 `<use>`/transform/渐变近似/connector 映射）与 `app_fritzing.cpp` 的导入流程；
- 菜单与 i18n（本仓用 `tr()` 双语 key，上游的 `uitext.h`/`textfmt.h` 不适用）；
- 版本与兼容：skin 进入 `.dez` 后需 `kProjectVersion` 升版与旧文件兼容；
- 测试：解析器单测（真实 `.fzpz` 夹具）、导入失败路径、skin 往返、headless 截图。
  建议先做「导入为新零件」，skin 二期。

### 2. 活规格的容差角落（上游 `e768690` 后半）

`stressSpecs`：把电阻/电容/电感/供电按容差取边界，逐个角落重跑 specs，报告「哪条规格在哪个角落失效」。
需要 `checkSpecs` 可对临时文档求值（现已支持）+ 容差解析（本仓有 `parseSI`/`prop("tolerance")`）+ `check_specs {tolerances: true}`。
目前 MCP 的 `check_specs` 不接受 `tolerances`（schema 未暴露该字段），UI 也不显示角落结果。

### 3. AI 面板内直接预览 `look` 图片

图片已按 MCP image content block 返回给客户端（Claude Code / Cursor / 应用内 agent），
但本仓 AI 面板的 `ChatMsg` 只有文本，聊天流里看不到图。需要给 `ChatMsg` 加图片通道
（PNG → `imageImport` 或 `SDL_LoadPNG_IO` → 纹理缓存 → `panels_ai` 绘制）。

### 4. `tidy_wires` MCP 工具（上游 `6dc6582`）

`tidyWires()` 已在 `src/tools.h`/`src/tidy.cpp`，但作为文档写工具必须进 operation ledger：
新增 `CommandKind::TidyWires`、`commandName` 映射、`operation_registry.h` 的 tool→command 表、
`stage()` 调用与契约 oracle 追加。约半天。

### 5. `--demo` 脚本录制器（上游 `04822c1`）

上游用 ffmpeg 管道出片；本仓已有 `--screenshot`/`--frames`/`--record` 与自研 MP4（minih264/minimp4）。
再维护一套脚本 overlay 管线收益低，暂不做；宣传片可用现有入口。

### 6. Wokwi 风格点击走线（上游 `25e7999`）

本仓已有拖拽连线、走线整理（`tidy.cpp`）、线色记忆；缺「点击落点→直角走线状态机、最近引脚磁吸、0-9 改色」。
需要改 `App::DragMode` 与 `canvas.cpp` 的 `pinAt`/命中逻辑，属交互层中等风险改造，暂缓。

### 7. 构建告警清理（上游 `224db73` 的另一半）

基线仍有：`src/sim.cpp:234` range-loop-construct、`src/ngspice_backend.cpp:81` unused-function。
CI 未开 `-Werror`，清理可另开一个「构建无告警」提交。

### 8. 画布上的规格徽章

上游在违规元件上画 ✗ 徽章；本仓当前只在 AI 面板列规格结果。属 UI 增强，可与第 3 项合并做。
