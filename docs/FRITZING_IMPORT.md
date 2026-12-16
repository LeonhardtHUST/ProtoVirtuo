# Fritzing `.fzpz` 导入：可行性设计与落地方案

状态：**设计稿（待评审）** / 目标版本：0.10 / 上游参考：`rORrEtboLt/designElectronics` `0d0b690`（2251 行，19 文件）

## 0. 结论摘要

上游实现自带 inflate、ZIP、XML 解析和 SVG 图元转换，移植时无需引入新依赖。主要工作是把图元和派生定义接入本仓库的资源模型。

1. **借用外观**。每个实例都必须绑定到按内容寻址的精确定义（`DefinitionRef{kind,id,content_hash,variant}`）。通过属性修改几何形状会触发 `GEOMETRY_OVERRIDE_REQUIRES_NEW_DEFINITION`。因此，每种外观都生成一个只保存在当前文档中的派生组件（document-only），有独立的定义和哈希值。这样可以撤销外观变更、保留版本历史，也能避免上游实例 `skin` 字段和全局注册表带来的跨文档影响。
2. **SVG 填充**。现有的 `POLY` 只能绘制单环，无法表示孔洞。为支持带孔图形和奇偶填充规则，需要引入上游的三角形填充图元 `Prim::MESH`。
3. **文件兼容性**。按设计，`.dez` 读取版本 4 和 5。没有派生定义和 MESH 的工程仍写入 `version: 4`，以便 0.9.x 继续打开。只要包含其中一项，就写入 `version: 5`，让旧构建明确拒绝打开，避免绘制错误。组件模型（`.dezpart`）原计划读取版本 3 和 4，含 MESH 时写入 `version: 4`。实际采用的封装版本见 §14。
4. **工作量与风险**。预计分 3 期完成，共需 **8–14 人日**（含验证）。主要风险是 SVG 特性支持不全和引脚匹配率偏低，处理方式见 §6 和 §11。

2026-12-06 确定了三项设计决策，详见 §13。

- 工程按内容选择版本 4 或 5，仅在含派生定义或 MESH 时写入版本 5。
- 提供 `--import-fritzing` CLI，供自动化测试、批量导入和无 GUI 环境使用。
- 导入对话框列出完整的署名与许可信息。属性面板始终显示摘要和“使用自身外观”按钮。

## 1. 上游能力盘点（`0d0b690`）

| 模块 | 行数 | 依赖 | 本仓可复用性 |
|---|---|---|---|
| `Inflater`（RFC1951，puff 参考实现） | ~170 | 无 | 原样移植 |
| `unzipArchive`（中央目录 + raw inflate） | ~30 | 上面的 inflate | 原样移植 |
| `XmlReader` + `decodeEntities` | ~120 | 无 | 原样移植 |
| `SvgConv`（path/shape/group/transform/`<use>`/CSS/渐变平均色/文本，含 ear-clip 三角化） | ~700 | XML reader | 原样移植，补上限保护 |
| `parseFritzingPart` / `loadFritzingPart`（`.fzp` 元数据 + connector 映射） | ~180 | XML reader、unzip | 移植 |
| `makeFritzingSkin`（引脚名匹配、四向旋转、中位偏移、≥75% 匹配门槛、未匹配引脚排一行） | ~105 | partlib | 移植，输出改为派生描述符 |
| `fritzingPartDef`（“作为新零件”：BB 图元 + SCH 方框 + 引脚） | ~70 | partlib | 移植，产出 document-only 组件 |
| `app_fritzing.cpp`（对话框、应用/撤销外观、署名提示） | 115 | app/UI | 重写（本仓 i18n 与菜单结构不同） |
| `main.cpp` 自检与 CLI | 105 | — | 自检移植；CLI 可选（见 §10） |

上游注释和实现列出的支持范围一致，包括 path、基本形状、group、transform、`<use>`、CSS class、渐变（取平均色）和简单文本。转换时会跳过嵌入位图、mask、clipPath 和 filter。本仓库应保持相同的支持范围，并在失败时指出未转换的部分。

## 2. 本仓约束（决定了架构选择）

| 约束 | 证据 | 对设计的影响 |
|---|---|---|
| 实例绑定内容寻址的精确定义 | `PartInst::definition`（`pv::ResourceSnapshot`）、`bindDefinition()`（`doc.cpp:79`） | 每个外观变体都要有独立定义，不能只切换实例的渲染方式 |
| 禁止用属性覆盖几何 | `geometryOverride()` + `GEOMETRY_OVERRIDE_REQUIRES_NEW_DEFINITION`（`doc.cpp:724, 890, 1260`） | 上游 `skin` 字段等价于几何覆盖，直接移植会违反不变量 |
| 原生工程版本精确匹配 4 | `doc.cpp:1139` `integer(j["version"], 4, 4)`；`pv::kProjectVersion = 4`（`resource_types.h:17`）；`tests/contracts/types.cpp` 静态断言 | 需要版本策略（§7） |
| 文档中的定义必须通过校验并参与哈希计算 | `validateResource()`、`DocumentResources::load/add`（`document_resources.h`） | 派生定义要新增 document-only 校验分支 |
| 组件描述符已有 `compatibility` 保留语义 | `resource_validation.cpp:433-441`（非 legacy 的 `compatibility` 必须是合法 legacy alias） | 不能用 `compatibility.derived_from` 标记派生资源；用 `variant.kind = "derived"` |
| 无 inflate/zip | `grep inflate src/` 仅注释；`web.cpp` 只有 deflate **写** | 移植上游 inflate/zip |
| nanosvg 只做栅格化 | `image_impl.cpp` | SVG **矢量**转换不能复用，需移植上游 `SvgConv` |
| 所有界面文案走 i18n | `tr()/trf()` + `i18n/{en,zh-CN}.json`；`tools/i18n_check.py --strict` 在 CI | 上游的 `uitext.h`/`textfmt.h` 不适用；新增 key 必须双语 |
| 文档写操作必须进命令台账 | `CommandKind`/`documentCommandId`/`stage()`（`commands/*.h`） | 导入/应用外观/撤销外观都要新增 CommandKind 并产出回执 |

## 3. 方案对比

| 方案 | 描述 | 优点 | 缺点 | 结论 |
|---|---|---|---|---|
| A. 上游原样：`PartInst.skin` + 进程级 `registerSkin` + `.dez` 的 `skins` 数组 | 移植 `PartSkin/skinnedDef`，绘制时 `def = skinnedDef(base, skin)` | 改动最小、与上游逐行对应 | 违反“几何来自精确定义”的约束；实例 digest 与实际几何不一致（网表/DRC/导出/命中可能各取一边）；全局注册表跨文档泄漏，撤销/版本历史难保证 | 不采用 |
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
- 保存派生实例时，`freezeClassic()` 直接返回已绑定的定义。`encode()` 根据实例引用和派生资源的 base 引用计算资源闭包。即使没有实例直接引用基础定义，也要将其写入工程（`Document::storedResources`），否则重新打开时会报 `DERIVED_BASE_UNRESOLVED`。
- 含派生（或 MESH 图稿）的工程写 `version: 5`；否则仍写 4（见 §7）。
- 撤销“借用外观”时，通过一条文档命令将实例重新绑定到基础定义。

### 4.4 "作为新零件"导入

`fritzingPartDef()` 产出的零件也是 document-only 组件（`meta.id = fz_<hash>`，`part.type = fz_<slug>`，`views = BB|SCH`，无 sim、无 PCB）。默认不安装到用户库。如需安装，可使用现有的自定义零件模型导入方式（`.dezpart`，需组件版本 4 支持 MESH，见 §7）。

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

1. 检查文件头。以 `PK\x03\x04` 开头的文件交给 `unzipArchive` 解压。为防止压缩炸弹，单个文件不得超过 8 MiB，解压总量不得超过 32 MiB，条目数不得超过 512。其他文件沿用上游逻辑，按单个 `.fzp` 文件和同目录的 SVG 解析。
2. 从 `.fzp` 读取元数据（`moduleId/title/author/description/url/label`）、连接器（`id/name/description` 和面包板坐标）及总线。
3. 按 `.fzp` 中的 `image` 文件名解析 SVG 相对路径。由 `SvgConv` 输出 `std::vector<Prim>`。渐变取平均色。颜色解析失败时改用中性灰并记录警告。遇到位图、mask、clip 或 filter 时跳过并记录警告。
4. 根据导入方式创建组件。
   - **作为新零件**时，`fritzingPartDef()` 生成仅在当前文档中使用的组件，再由 `CommandKind::AddFritzingPart` 添加并自动放置零件，生成回执。
   - **借用外观**时，`makeFritzingSkin()` 根据归一化后的 `pins[].name/id` 匹配选中实例的基础定义。算法尝试四个旋转方向，取偏移量的中位数，同名引脚的权重加倍。至少匹配 2 个引脚且匹配率达到 75% 时，才生成派生组件，并通过 `CommandKind::ApplyPartSkin` 重新绑定实例。
5. 匹配不足时，对话框提示“匹配了 N/M 个引脚，未应用”。若 SVG 含不支持的特性，仍应用外观并列出警告。若 `.fzpz` 结构损坏，则返回相应错误码（`NOT_A_ZIP`、`FZP_MISSING`、`SVG_MISSING`、`NO_CONNECTORS`）。
6. 用户点击属性面板中的“使用自身外观”时，`CommandKind::RemovePartSkin` 将实例重新绑定到基础定义。

图元和引脚位置经过 `rotQ` 旋转和偏移后，转换为零件自身坐标（mils）。偏移量沿用上游 `snapf` 的吸附方式，使已有引脚与 100 mil 网格上的面包板孔对齐。

## 7. `.dez` 与组件版本方案

### 7.1 现状

- 工程：`pv::kProjectVersion = 4`；原生读取要求 `version == 4`（`doc.cpp:1139`）；`tests/contracts/types.cpp` 静态断言、`tests/contracts/check_examples.py` 断言 `("ProtoVirtuo", 4)`。
- 组件：`kComponentVersion = 3`（`resource_types.h:24`）。

### 7.2 规则（推荐）

| 写入内容 | 工程 `version` | 组件 `version` | 旧 0.9.x 构建的行为 |
|---|---|---|---|
| 无派生定义、无 MESH | 4（不变） | 3 | 正常打开 |
| 有派生定义或 MESH | **5** | **4** | 拒绝打开并提示“版本不支持”，避免绘制错误 |

读取侧：工程接受 `4..5`，组件接受 `3..4`；其余校验不变（未知字段仍按现有规则处理）。`kProjectVersion` 拆成 `kProjectVersionMin/Max`（或 `kProjectVersion=5` + `kProjectVersionMin=4`），写入时由 `Document::serialize()` 决定。

### 7.3 迁移与回滚

- 无需重写已有数据。v4 文件沿用原有加载流程，保存时若仍无派生定义和 MESH，继续写入 v4。
- 自动保存/版本历史：与工程同版本；回滚到 v4 版本即回到无派生状态。
- 旧构建拒绝打开 v5 文件（当前报错为 `PROJECT_VERSION_OR_SHAPE`），避免绘制错误。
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

三项决策及其依据见 §13。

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

经用户授权，实现负责人（工程队长）作出以下三项决定，并记入设计评审 PR。

### D1. 版本策略：按内容写 4/5（不统一写 5）

- 无派生定义且无 MESH 的工程继续写 `version: 4`；含派生定义或 MESH 写 `version: 5`。
- 读取接受 4–5，组件模型接受 3–4。
- 绝大多数工程没有派生外观，沿用 v4 便于与 0.9.x 用户交换文件。统一写入 v5 虽然能省去一次判断，却会让旧构建无法打开任何新文件。
- `serialize()` 需要检查工程是否包含派生定义或 MESH。§7.4 列出了两种写入方式的测试。

### D2. 提供 `--import-fritzing` CLI

- 形态：`--import-fritzing FILE [--as-look] [--select N] [--out FILE]`；`--as-look` 时对选中实例应用外观，否则作为新零件加入。
- CI 和无 GUI 环境可通过 CLI 自动导入，脚本也能批量处理文件。CLI 只封装参数，导入函数与 GUI 对话框共用。
- CLI 和 GUI 使用相同的校验流程与命令台账，都遵守 document-only 规则。原方案在省略 `--out` 时输出 `<FILE>.dez`。ProtoVirtuo 1.0 会将输入文件的扩展名替换为 `.pvt`。

### D3. 署名/许可：两处显示，层次不同

- 导入对话框列出完整署名、来源、许可原文和警告，方便用户核对后决定是否接受。
- 属性面板始终显示摘要和“使用自身外观”按钮，方便用户在分享前核对许可或撤销外观。
- 两处显示的署名与许可信息来自同一份 `PartSkin` 元数据。

## 14. 实施进展（2026-12-06）

- **P0 MESH**：已合入（`Prim::MESH`，`c3705b6`）。
- **P0 派生资源 + 门禁修复**：已合入（PR #7 建模；PR #10 修 load/save 门禁、闭包键名、版本写入、compatibility 与 geometry_properties 规则）。
- **P1 解析器**：已合入（`src/fritzing.*`，PR #9；Windows 的 `M_PI` 问题已修）。
- **P2 导入器**：本 PR——`src/fritzing_import.*`（pin 匹配、派生描述符、作为新零件）、`File ▸ Import Part (.fzpz)`、`Part ▸ Use a Part Look / Use Own Look`、`--import-fritzing` CLI、en/zh-CN 文案、`pv_fritzing_import_cli` 端到端测试。
- **2026-12-06 补充**：`.dezpart` 在含 MESH 时写版本 3（读取接受 1–3，旧构建明确拒绝）；可在导入结果对话框中选择“加入零件库”，或在 CLI 中使用 `--install`；`pv_fritzing_import_cli` 覆盖安装与版本。
- **真实零件抽样**：`tests/fritzing/real/fetch_and_report.py` 从 fritzing-parts 取 8 个不同零件（电阻、555、1602 LCD、Arduino Nano、AM2302、Grove OLED、继电器、电位器）全部导入成功（8/8 PASS，无 warning），产物均为 version 5（含 MESH）。测试样本不随仓库分发，可运行脚本复现。最新结果见 `tests/fritzing/real/report.md`。
- **仍待做**：借用真实零件外观时，若引脚名称与目标零件不匹配，需提供手动选择界面。还需改进安装后在用户库中查找零件的体验，并支持写入组件版本 4 的 `.dezpart` 文件（目前用封装版本 3 表示 MESH）。
