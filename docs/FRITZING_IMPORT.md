# Fritzing `.fzpz` 导入：可行性设计与落地方案

状态：**设计稿（待评审）** · 目标版本：0.10 · 上游参考：`rORrEtboLt/designElectronics` `0d0b690`（2251 行，19 文件）

## 0. 结论摘要

1. **可行**。上游实现是自包含的（自带 inflate、zip、XML、SVG→图元转换），不引入新依赖；本仓缺的只是"把图元与派生定义接入现有精确资源模型"。
2. **架构选择：把"借用外观"实现为文档内的派生组件资源（document-only），而不是上游的实例 `skin` 字段 + 全局注册表。** 原因：本仓文档格式要求每个实例绑定一个内容寻址的精确定义（`DefinitionRef{kind,id,content_hash,variant}`），并且显式禁止"通过属性改几何"（`GEOMETRY_OVERRIDE_REQUIRES_NEW_DEFINITION`）。派生资源天然满足这两条：外观变体 = 新定义、新 hash；同时天然可撤销、可进版本历史、不会跨文档泄漏。
3. **需要新增图元 `Prim::MESH`**（三角形填充）。上游用它表达带洞/奇偶规则的 SVG 填充；本仓 `POLY` 只能画单环，无法表达洞。MESH 是唯一务实选择。
4. **`.dez` 版本策略：读取接受 4–5，写入按内容选择**——不含派生定义的工程继续写 `version: 4`（旧 0.9.x 构建仍能打开）；含派生定义的写 `version: 5`（旧构建明确拒绝，而不是静默画错）。组件模型（`.dezpart`）同理：含 MESH 写 `version: 4`，读取接受 3–4。
5. 工作量：**8–14 人日**（含验证），分 3 期；风险集中在 SVG 覆盖度与引脚匹配率，两者都有明确的降级路径。

三项待拍板事项已决定（2026-12-06，决策记录见 §13）：

- 版本策略：**按内容写 4/5**（无派生写 4，有派生或 MESH 写 5）；
- **提供 `--import-fritzing` CLI**（自动化测试、批量导入、无 GUI 环境）；
- 署名/许可：**导入对话框显示完整清单，属性面板常驻摘要 + "使用自身外观"**。

## 1. 上游能力盘点（`0d0b690`）

| 模块 | 行数 | 依赖 | 本仓可复用性 |
|---|---|---|---|
| `Inflater`（RFC1951，puff 参考实现） | ~170 | 无 | 原样移植 |
| `unzipArchive`（中央目录 + raw inflate） | ~30 | 上面的 inflate | 原样移植 |
| `XmlReader` + `decodeEntities` | ~120 | 无 | 原样移植 |
| `SvgConv`（path/shape/group/transform/`<use>`/CSS/渐变平均色/文本，含 ear-clip 三角化） | ~700 | XML reader | 原样移植，补上限保护 |
| `parseFritzingPart` / `loadFritzingPart`（`.fzp` 元数据 + connector 映射） | ~180 | XML reader、unzip | 移植 |
| `makeFritzingSkin`（引脚名匹配、四向旋转、中位偏移、≥75% 匹配门槛、未匹配引脚排一行） | ~105 | partlib | 移植，输出改为派生描述符 |
| `fritzingPartDef`（"作为新零件"：BB 图元 + SCH 方框 + 引脚） | ~70 | partlib | 移植，产出 document-only 组件 |
| `app_fritzing.cpp`（对话框、应用/撤销外观、署名提示） | 115 | app/UI | 重写（本仓 i18n 与菜单结构不同） |
| `main.cpp` 自检与 CLI | 105 | — | 自检移植；CLI 可选（见 §10） |

能力边界（上游注释与实现一致）：支持 path、基本形状、group、transform、`<use>`、CSS class、渐变（取其平均色）、简单 text；**跳过**嵌入位图、mask、clipPath、filter。本仓应保持同一承诺，并在失败信息里说清"哪一部分没有转换"。

## 2. 本仓约束（决定了架构选择）

| 约束 | 证据 | 对设计的影响 |
|---|---|---|
| 实例绑定内容寻址的精确定义 | `PartInst::definition`（`pv::ResourceSnapshot`）、`bindDefinition()`（`doc.cpp:79`） | 外观变体必须是"另一个定义"，不能是实例上的渲染开关 |
| 禁止用属性覆盖几何 | `geometryOverride()` + `GEOMETRY_OVERRIDE_REQUIRES_NEW_DEFINITION`（`doc.cpp:724, 890, 1260`） | 上游 `skin` 字段等价于几何覆盖，直接移植会违反不变量 |
| 原生工程版本精确匹配 4 | `doc.cpp:1139` `integer(j["version"], 4, 4)`；`pv::kProjectVersion = 4`（`resource_types.h:17`）；`tests/contracts/types.cpp` 静态断言 | 需要版本策略（§7） |
| 文档定义必须过校验并参与 hash | `validateResource()`、`DocumentResources::load/add`（`document_resources.h`） | 派生定义要新增 document-only 校验分支 |
| 组件描述符已有 `compatibility` 保留语义 | `resource_validation.cpp:433-441`（非 legacy 的 `compatibility` 必须是合法 legacy alias） | 不能用 `compatibility.derived_from` 标记派生资源；用 `variant.kind = "derived"` |
| 无 inflate/zip | `grep inflate src/` 仅注释；`web.cpp` 只有 deflate **写** | 移植上游 inflate/zip |
| nanosvg 只做栅格化 | `image_impl.cpp` | SVG **矢量**转换不能复用，需移植上游 `SvgConv` |
| 所有界面文案走 i18n | `tr()/trf()` + `i18n/{en,zh-CN}.json`；`tools/i18n_check.py --strict` 在 CI | 上游的 `uitext.h`/`textfmt.h` 不适用；新增 key 必须双语 |
| 文档写操作必须进命令台账 | `CommandKind`/`documentCommandId`/`stage()`（`commands/*.h`） | 导入/应用外观/撤销外观都要新增 CommandKind 并产出回执 |

## 3. 方案对比

| 方案 | 描述 | 优点 | 缺点 | 结论 |
|---|---|---|---|---|
| A. 上游原样：`PartInst.skin` + 进程级 `registerSkin` + `.dez` 的 `skins` 数组 | 移植 `PartSkin/skinnedDef`，绘制时 `def = skinnedDef(base, skin)` | 改动最小、与上游逐行对应 | 违反"几何来自精确定义"不变量；实例 digest 与实际几何不一致（网表/DRC/导出/命中可能各取一边）；全局注册表跨文档泄漏，撤销/版本历史难保证 | 不采用 |
| **B. 派生组件资源（推荐）** | 外观 = 以基础定义为蓝本，替换 `part.graphics.breadboard` 与 `pins[].pos.breadboard`，生成新的 document-only 组件；实例重绑到它 | 符合精确身份；hash 覆盖几何；随文档保存/撤销/版本历史；库与 bundle 路径可拒绝；无全局状态 | 需要新增 document-only 校验分支与派生元数据；每个 (基础定义 × 外观) 多一行资源（按 hash 去重） | **采用** |
| C. 混合：`.dez` 存紧凑 skin 记录，加载时派生 | 文件小 | 派生必须确定性且与保存时 hash 一致；加载器要重建描述符，校验路径复杂；旧构建更看不懂 | 收益小、复杂度高 | 不采用 |

## 4. 数据模型

### 4.1 新图元 `Prim::MESH`

- `Prim::Kind` 追加 `MESH`；`pts` 为**三角形顶点串**（每 3 个一组），`fill` 生效、`stroke`/`w` 忽略。
- JSON：`{"k":"mesh","pts":[[x,y],…],"fill":"#rrggbb"}`（与现有 prim JSON 风格一致）。
- 合并优化：相邻同色 MESH 在导入时合并为一个 prim（上游 `emitFill` 已如此）。

### 4.2 派生组件描述符（document-only）

在现有组件描述符上新增 **`variant.kind = "derived"`** 与两个字段：

```jsonc
{
  "format": "ProtoVirtuo-part", "version": 3,
  "meta": {"id": "fz_5f0c…", "name": "ESP32 DevKitC (Fritzing look)",
           "source": "esp32-devkit.fzpz", "author": "…", "notes": "artwork: CC BY-SA"},
  "variant": {
    "kind": "derived",
    "base": {"kind": "component", "id": "esp32_devkit", "content_hash": "…", "variant": "default"},
    "skin": {"id": "fz-…", "title": "ESP32 DevKitC", "author": "…",
             "source": "esp32-devkit.fzpz", "license": "CC BY-SA 4.0"}
  },
  "part": { /* 基础 PartDef JSON：type 不变；仅 graphics.breadboard 与 pins[].pos.breadboard 被替换 */ }
}
```

校验规则（新增 `ResourceValidationOptions::allowDocumentDerivedComponent`）：

1. 只有设置了该选项、且**不是** bundle/closure 行的资源可以是 `variant.kind = "derived"`；否则报 `DERIVED_COMPONENT_DOCUMENT_ONLY`（与 PCB substrate 的 `PCB_SUBSTRATE_DOCUMENT_ONLY` 同构）。
2. `base` 必须是合法的 `DefinitionRef`，且**必须在同一文档的资源闭包里**（导入时基础定义一定存在；这条让"引脚集合一致"可校验）。
3. `part.type` 必须等于基础定义的 `part.type`；`pins[].id` 集合、引脚顺序与引脚的 `name`/`schematic`/`pcb`/`pad`/`drill`/`padH`/`square` 必须与基础一致；`views`、`sim`、`simParams`、`holes`、`buses`、`propertyDefs`（线格式，不是 C++ 成员名 `propDefs`）、`properties`（线格式，对应 `defaults`）、`labelPrefix`、`isBreadboard`、`isBoard`、`netProp`、`valueProp`、`silkscreen`、`tags`，以及 `schematic`/`pcb` 的 graphics 必须与基础一致（只允许 BB 几何不同）。
4. `meta.id` 必须是新逻辑 id（`fz_<hash>`），不得占用内建/保留 id；派生资源**禁止** `compatibility` 块（基础内建描述符通常带 `compatibility.legacy_type`，生成派生时要**剥掉**它）。
5. `electrical`/`block` 必须与基础定义**完全一致**（派生可以携带它们，但不能改变行为）；`variant.geometry_properties` 与 `variant.editable_properties` 也必须与基础一致——它们是实例允许覆盖几何的唯一依据。

### 4.3 实例绑定

- `PartInst.type` 保持基础类型（`esp32_devkit`），`definition` 指向派生资源；`props`、`net_scope`、`code`、`placement` 全部不变。
- 保存时 `freezeClassic()` 对派生实例直接返回已绑定的定义；`encode()` 以"实例引用 + 派生行的 base 引用"为闭包，基础行即使没有实例直接引用也会写出（`Document::storedResources`），否则重开会 `DERIVED_BASE_UNRESOLVED`。
- 含派生（或 MESH 图稿）的工程写 `version: 5`；否则仍写 4（见 §7）。
- 撤销"借用外观" = 把实例重绑回基础定义（同样是一次文档命令）。

### 4.4 "作为新零件"导入

`fritzingPartDef()` 产出的零件也是 document-only 组件（`meta.id = fz_<hash>`，`part.type = fz_<slug>`，`views = BB|SCH`，无 sim、无 PCB）。不安装进用户库；后续如需"装入库"，走已有的自定义零件模型通道（`.dezpart`，需组件版本 4 支持 MESH，见 §7）。

## 5. 渲染与几何落点清单（MESH）

| 文件:函数 | 改动 |
|---|---|
| `gfx.h/gfx.cpp` | 新增 `fillTris(const std::vector<Vec2>&, uint32_t)`（循环 `tri()`）；`gfx.h` 声明 |
| `canvas.cpp:drawPrims`（`switch (pr.kind)`，约 1183-1260） | 新增 `case Prim::MESH`：屏幕变换后 `fillTris` |
| `export.cpp` 两处 prim 绘制（约 226、403 附近） | SVG：每组 3 点输出一个 `<path d="M…L…L…Z">` 或合并 `<polygon>`；其他导出（PNG 走 canvas）自动复用 |
| `partlib.cpp:kindName/prims JSON/partDefFromJson`（约 1737、1809、1888） | `"mesh"` 读写；`pts` 复用现有数组编码 |
| `partlib.cpp:computeBounds`（约 95-102） | MESH 纳入包围盒（遍历 `pts`） |
| 命中测试/图标/缩略图 | 走 `bounds` 与 `drawPrims`，无需单独改；`drawPartIcon` 复用绘制路径 |
| 自定义零件模型（`.dezpart`） | 允许 `mesh`；含 MESH 时组件 `version: 4` |

## 6. 导入流水线

1. **读取**：文件 → 若是 `PK\x03\x04` 走 `unzipArchive`（限制：单文件 ≤ 8 MiB、总解压 ≤ 32 MiB、条目 ≤ 512，防 zip bomb）；否则按单文件 `.fzp` + 同目录 SVG 解析（上游同款）。
2. **解析 `.fzp`**：`moduleId/title/author/description/url/label`、connectors（`id/name/description`、breadboard 坐标）、buses。
3. **解析 SVG**：相对路径解析（`.fzp` 内的 `image` 文件名），`SvgConv` 输出 `std::vector<Prim>`；颜色解析失败用中性灰并记 warning；渐变取平均色；位图/mask/clip/filter 跳过并记 warning。
4. **两种目标**：
   - **作为新零件**：`fritzingPartDef()` → 生成 document-only 组件 → `CommandKind::AddFritzingPart`（新增零件 + 自动放置 + 回执）。
   - **借用外观**：`makeFritzingSkin()` 匹配当前选中实例的基础定义（按 `pins[].name/id` 的归一化键；四向旋转 + 中位偏移；名字一致者双倍权重；≥75% 且至少 2 个匹配才接受）→ 生成派生组件 → `CommandKind::ApplyPartSkin`（重绑选中实例）。
5. **降级与拒绝**：匹配不足 → 对话框说明"匹配了 N/M 个引脚，未应用"；SVG 有未支持特性 → 应用成功但列 warning；`.fzpz` 结构损坏 → 明确错误码（`NOT_A_ZIP`、`FZP_MISSING`、`SVG_MISSING`、`NO_CONNECTORS`）。
6. **撤销外观**：`CommandKind::RemovePartSkin`（重绑回基础定义），属性面板提供"使用自身外观"。

坐标与网格：图元与引脚位置按 `rotQ` + 偏移变换到零件自身坐标（mils），偏移吸附到 100 mil 网格上的已有引脚（上游 `snapf` 同款），保证面包板孔对齐。

## 7. `.dez` 与组件版本方案

### 7.1 现状

- 工程：`pv::kProjectVersion = 4`；原生读取要求 `version == 4`（`doc.cpp:1139`）；`tests/contracts/types.cpp` 静态断言、`tests/contracts/check_examples.py` 断言 `("ProtoVirtuo", 4)`。
- 组件：`kComponentVersion = 3`（`resource_types.h:24`）。

### 7.2 规则（推荐）

| 写入内容 | 工程 `version` | 组件 `version` | 旧 0.9.x 构建的行为 |
|---|---|---|---|
| 无派生定义、无 MESH | 4（不变） | 3 | 正常打开 |
| 有派生定义或 MESH | **5** | **4** | 明确拒绝（"版本不支持"），不会静默画错 |

读取侧：工程接受 `4..5`，组件接受 `3..4`；其余校验不变（未知字段仍按现有规则处理）。`kProjectVersion` 拆成 `kProjectVersionMin/Max`（或 `kProjectVersion=5` + `kProjectVersionMin=4`），写入时由 `Document::serialize()` 决定。

### 7.3 迁移与回滚

- 不需要数据重写：v4 文件按原路径加载；保存时若内容仍不含派生定义，继续写 v4。
- 自动保存/版本历史：与工程同版本；回滚到 v4 版本即回到无派生状态。
- 旧构建打开 v5：明确失败（当前 `PROJECT_VERSION_OR_SHAPE`），符合"宁可拒绝、不可画错"。
- 文档更新：`docs/FILE_FORMAT.md`（version 语义、派生组件、MESH）、`docs/UPSTREAM_GAPS.md`（第 1 项改为已实现）、`docs/MCP.md` 无需改（导入走文件对话框/CLI）。

### 7.4 测试清单（版本相关）

- `tests/contracts/types.cpp` 静态断言改为 `kProjectVersionMax == 5 && kProjectVersionMin == 4`；
- `check_examples.py` 允许 4 或 5（示例文件仍为 4）；
- 新增往返用例：派生工程保存 → 读回 → 定义 hash 与几何一致；无派生工程保存仍为 4；
- 拒绝用例：v5 但 reader 只支持 4 的模拟（直接断言旧校验函数行为）；
- `.dezpart` 含 MESH 往返 + 旧版本拒绝。

## 8. UI / UX 与 i18n

- `File ▸ Import Part (.fzpz)…`（新 key：`menu.file.import_part`、`dlg.fritzing.title` 等）。
- `Part ▸ Use a Part Look (.fzpz)…`（仅当选中实例的基础定义可接收外观时启用）；`Part ▸ Use Own Look`（撤销外观）。
- 导入结果对话框：匹配 N/M 引脚、旋转角度、未匹配引脚清单、**完整署名与许可原文**、warning 列表（一次性核对，用户当场决定是否保留）。
- 属性面板：常驻摘要"外观：<title> by <author>（<license>）"与"使用自身外观"按钮（分享/复用时可随时查证与撤销）。
- 所有文案入 `i18n/en.json` + `i18n/zh-CN.json`；`tools/i18n_check.py --strict` 必须通过。

## 9. 测试策略

1. **单元**（`--selftest` 或独立 C++ 测试）：inflate 固定/动态 Huffman 块；zip 目录与损坏包；XML 实体；SVG path/transform/`<use>`/CSS/渐变平均色；三角化（含洞、自交退化）；引脚匹配（正例/不足 75%/名字冲突/旋转 90°/未匹配排一行）。
2. **夹具**：测试内用 deflate 写者生成合成 `.fzpz`（本仓已有 deflate 实现，可作为测试数据生成器），避免二进制夹具进库；另存 1–2 个真实社区零件（许可允许再分发）作回归。
3. **往返**：派生资源 hash 稳定；保存/加载后几何与引脚位置一致；撤销外观后定义回到基础 hash。
4. **集成**：CLI `--import-fritzing FILE [--as-look] [--select N] [--out FILE]` 在无 GUI 下完成导入并保存，供 CI 与批量导入使用；`--selftest` 覆盖两种入口。
5. **GUI（Headless）**：真实 Xvfb 窗口打开设计 → 选中元件 → 触发导入（用测试注入路径或 `--import-fritzing` + `--screenshot`）→ 截图核对面包板外观与署名对话框。
6. **回归**：现有 14 项 CTest 全绿；`docs/contracts` 示例不受影响。

## 10. 分阶段计划与工作量

| 阶段 | 内容 | 估算 | 交付判据 |
|---|---|---|---|
| P0 spike | `Prim::MESH`（gfx/canvas/export/JSON/bounds）+ 手写一个派生组件描述符完成保存/加载/渲染往返 | 1–2 人日 | MESH 渲染正确；派生资源 hash 稳定；CTest 绿 |
| P1 解析器 | inflate/zip/XML/SVG/三角化移植 + 上限保护 + 单元测试 | 3–5 人日 | 合成 `.fzpz` 全流程通过；真实零件 1–2 个通过 |
| P2 语义 | 新零件导入、skin 匹配与派生生成、3 个新 CommandKind、撤销/重做、属性面板、错误降级 | 3–5 人日 | 两种入口端到端；撤销后 hash 复原；i18n 严格检查通过 |
| P3 收口 | 版本策略落地（读取 4–5 / 条件写 5、组件 3–4）、文档、CI、许可提示、Headless GUI 用例 | 1–2 人日 | 文档齐全；CI 全绿；GUI 截图证据 |

风险缓冲：SVG 覆盖度与真实零件差异是主要不确定项，建议 P1 结束前用 ≥5 个真实 `.fzpz`（不同作者/工具版本）做一次抽样，决定是否扩大支持面。

## 11. 风险与开放问题

| 风险 | 影响 | 缓解 |
|---|---|---|
| SVG 特性覆盖不足（渐变/位图/mask） | 导入图稿缺块 | 明确 warning + 截图对照；必要时二期补 |
| 引脚匹配率低（非标准命名） | 外观无法应用 | ≥75% 门槛 + 未匹配清单；提示用户换零件 |
| MESH 数据量大（复杂 SVG 三角化） | 文件变大、渲染变慢 | 三角形上限（如 20k/件）、同色合并、按 hash 去重 |
| 版本升级影响旧客户端 | 旧构建拒绝 v5 | 条件写入（推荐）；发布说明明确 |
| 许可/署名 | 社区零件多为 CC BY-SA | 导入时记录作者/来源/许可并在属性面板展示；分享时随工程携带 |

三项开放问题已拍板，见 §13 决策记录。

## 12. 验收清单

- [ ] `Prim::MESH` 在 canvas/export/JSON/bounds 全链路正确，自检用例覆盖
- [ ] 合成 `.fzpz` 与 ≥2 个真实 `.fzpz` 导入成功（BB 图元 + 连接器）
- [ ] 借用外观：匹配 ≥75% 才应用；未匹配引脚排一行；失败有可读原因
- [ ] 派生资源 document-only：库/bundle 路径拒绝；同文档 hash 去重；保存/加载/撤销 hash 一致
- [ ] 版本：无派生写 4、有派生写 5；读 4–5；组件 3–4
- [ ] 新菜单/对话框/属性面板双语文案；i18n strict 通过
- [ ] Headless GUI 截图证据（导入后面包板外观 + 署名）
- [ ] `docs/FILE_FORMAT.md`、`docs/UPSTREAM_GAPS.md`、`docs/FRITZING_IMPORT.md` 同步

## 13. 决策记录（2026-12-06）

实现负责人（工程队长）决定，用户授权；三项均在设计评审 PR 中固化。

### D1. 版本策略：按内容写 4/5（不统一写 5）

- 无派生定义且无 MESH 的工程继续写 `version: 4`；含派生定义或 MESH 写 `version: 5`。
- 读取接受 4–5，组件模型接受 3–4。
- 理由：绝大多数工程不含外观派生，保持 v4 让 0.9.x 用户继续互操作；只有新语义真正需要的文件才升版。统一写 5 会让所有新文件在旧构建上打不开，兼容性代价远大于实现上省下的一个判断。
- 代价：`serialize()` 需要一个"内容是否含派生/MESH"的判断，测试要覆盖两种写入；已在 §7.4 列出。

### D2. 提供 `--import-fritzing` CLI

- 形态：`--import-fritzing FILE [--as-look] [--select N] [--out FILE]`；`--as-look` 时对选中实例应用外观，否则作为新零件加入。
- 理由：CI 与无 GUI 环境需要可自动化入口；导入逻辑与 GUI 对话框共用同一函数，CLI 只是薄封装；批量导入（脚本）也受益。
- 约束：CLI 走与 GUI 相同的校验与命令台账路径，不绕过 document-only 规则；`--out` 缺省时按 `<FILE>.dez` 命名。

### D3. 署名/许可：两处显示，层次不同

- 导入对话框：完整署名、来源、许可原文、warning 清单（一次性核对）。
- 属性面板：常驻摘要 + "使用自身外观"按钮（分享前可查证、可撤销）。
- 理由：许可是分享时的法律信息，需要常驻可查；导入瞬间则需要完整上下文帮助判断是否接受。两者不重复劳动，共用同一份 `PartSkin` 元数据。

## 14. 实施进展（2026-12-06）

- **P0 MESH**：已合入（`Prim::MESH`，`c3705b6`）。
- **P0 派生资源 + 门禁修复**：已合入（PR #7 建模；PR #10 修 load/save 门禁、闭包键名、版本写入、compatibility 与 geometry_properties 规则）。
- **P1 解析器**：已合入（`src/fritzing.*`，PR #9；Windows 的 `M_PI` 问题已修）。
- **P2 导入器**：本 PR——`src/fritzing_import.*`（pin 匹配、派生描述符、作为新零件）、`File ▸ Import Part (.fzpz)`、`Part ▸ Use a Part Look / Use Own Look`、`--import-fritzing` CLI、en/zh-CN 文案、`pv_fritzing_import_cli` 端到端测试。
- **2026-12-06 补充**：`.dezpart` 在含 MESH 时写版本 3（读取接受 1–3，旧构建明确拒绝）；导入结果对话框可"加入零件库"，CLI `--install` 同能力；`pv_fritzing_import_cli` 覆盖安装与版本。
- **真实零件抽样**：`tests/fritzing/real/fetch_and_report.py` 从 fritzing-parts 取 8 个不同零件（电阻、555、1602 LCD、Arduino Nano、AM2302、Grove OLED、继电器、电位器）全部导入成功（8/8 PASS，无 warning），产物均为 version 5（含 MESH）。fixture 不入库，脚本可复现；最新结果见 `tests/fritzing/real/report.md`。
- **仍待做**：真实零件的外观借用（pin 名称与目标零件不匹配时的用户选择 UI）；"装入用户库"后的库内检索体验；组件版本 4 的 `.dezpart` 写入（当前用 wrapper version 3 表达 MESH）。
