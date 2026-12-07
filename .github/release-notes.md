免费开源的面包板、原理图与 PCB 设计工具，支持实时仿真、Gerber 导出、版本历史和 MCP。

本仓库为 [LeonhardtHUST/ProtoVirtuo](https://github.com/LeonhardtHUST/ProtoVirtuo)，fork 自 [rORrEtboLt/designElectronics](https://github.com/rORrEtboLt/designElectronics)，保留原作者 Nesara Hippla 的 MIT 版权及第三方声明。

📖 **中文站点：** https://leonhardthust.github.io/ProtoVirtuo/ · 🌐 **网页编辑器：** https://leonhardthust.github.io/ProtoVirtuo/app/

## 1.0.0 更新

- **正式更名 ProtoVirtuo 1.0。** 可执行文件、macOS 应用包、Windows 程序、MCP `serverInfo`、用户数据目录都改为 ProtoVirtuo；旧 `designElectronics` 数据目录在首次启动时自动复制到新目录（不删除旧目录），旧版 bridge 客户端仍可连接。
- **新的 `.pvt` 工程格式入口。** 保存默认使用 `.pvt`，`.dez` 继续可读可写；旧工程与旧构建之间的兼容边界保持不变。
- **Fritzing 导入。** `.fzpz`（zip + SVG）解析为原生零件，可借用面包板外观并加入零件库；`.dezpart` 含 MESH 时写版本 3（旧构建明确拒绝）。
- **派生组件与 MESH。** 文档可携带 `variant.kind="derived"` 的文档专用组件；资源/画布支持三角网格图元；含派生或 MESH 的工程写文件版本 5。
- **MCP 与 AI。** `look` 返回三视图 PNG，`measure` 随时间采集信号，`list_parts` 支持同义词检索，活规格（living specs）可保存并自动复检。
- **体验与修复。** GUI 撤销/重做改走文档 CAS（版本单调）；仓库自带 `examples/*.dez` 重新导出；MCP 回放握手加固；CI 固定 SDL 3.4.22 / SDL_ttf 3.2.2 并加入五平台与 Xvfb GUI 门禁。

## 0.9.1 更新

- **Fritzing 导入。** 新增 `--import-fritzing` 与菜单入口：`.fzpz`（zip + SVG）解析为原生零件，缺少面包板外观时可借用现有面包板外观；可把导入结果加入零件库，`.dezpart` 含 MESH 时写版本 3（旧构建明确拒绝），CLI 会打印解析 warning。
- **派生组件资源。** 文档可携带 `variant.kind="derived"` 的文档专用组件（借用外观），闭包校验 base 必须同闭包、type/pins/行为一致；含派生/ MESH 的工程写文件版本 5，普通工程仍写 4。
- **MESH 图元。** 资源与画布支持三角网格图元（SVG/丝印导入基础），导出时 SVG 输出 mesh、Gerber 丝印跳过；现有设计与导出路径行为不变。
- **MCP 图像与测量。** `look` 返回面包板/原理图/PCB 三视图 PNG；`measure` 随时间采集信号；`list_parts` 支持同义词检索。
- **活规格（living specs）。** 设计可保存可复检的要求（`check_specs`/`add_spec`/`remove_spec`），AI 面板显示 ✓✗ 并自动复检。
- **修复。** GUI 撤销/重做改走文档 CAS，版本保持单调；仓库自带 `examples/*.dez` 重新导出，修复 0.9 加载器的 `AMBIGUOUS_LEGACY_OVERRIDE`；MCP 回放握手加固，降低高负载下的偶发超时。

## 0.9.0 更新

- **网络可以命名了。** 右侧新增 **网络** 页签：点 **选择引脚** 在画布上依次点选引脚，输入名称并 **建立网络**，这些引脚即使没有导线也逻辑相连；已有网络可重命名、清除名称或整体选中。名称大小写不敏感，与 GND/VCC/网络标签符号同名时自动合并——把引脚命名为 `gnd` 就真的接到地上。网络名会进入检查器、网表和 SPICE 导出，并随 `.dez` 保存：文件格式升到版本 4 新增可选的 `netLabels`；不使用命名的设计仍写版本 3，旧版本程序照常打开。删除元件会一并清理它的标签。
- **面包板自动布线。** 面包板视图新增 **自动布线**（工具栏、**布线** 菜单和右键菜单都有）。它为所有尚未连通的引脚对生成 90° 折线跳线：50 mil 栅格上的 A*，绕开器件本体、其他网络的引脚和已有导线，转弯与交叉有代价，颜色按网络固定；手工导线保留，上一次自动生成的导线会整体重排（`Wire::autorouted`）。
- **回流分析。** 仿真时选中一个网络并打开 **回流分析**（工具栏 **回流** 或 **工具 ▸ 仿真**），画布用发光导线和高亮描边标出电流流向 GND 的每一条支路，圆点沿真实电流方向流动，最大支路加粗并标注毫安数；左上角状态条给出总回流电流与最大支路。电流来自对求解器 stamp 的回放：每个器件模型注入各网络的电流在求解后按最终节点电压重算，因此电池、LED、三极管、逻辑芯片和开发板引脚都有符号正确的电流，且每个网络满足 KCL。支路从所选网络到 GND 做最宽路径分解；网络内部再按导线长度解一次小型 Laplacian，并联导线按 2:1 分流而不是“全有全无”。直流量测，电容按开路处理。
- **带电操作（实时仿真开关）。** 工具栏 **带电**（或 **工具 ▸ 仿真 ▸ 带电操作**）让电路在编辑时保持仿真：接线、移动元件或按开关时，电压、发光和回流高亮持续更新（约每秒 5 次），右上角显示 **带电操作中** 徽标；短路、过流等仍由既有的红色警告条提示。
- **统一的多选逻辑。** 层级面板等列表改为熟悉的文件管理器语义：单击只选该行，**Ctrl 单击**任意多选/取消，**Shift 单击**从上次位置连续选择。画布上元件与引脚是两类选择对象：默认 **Ctrl 选元件、Shift 选引脚**，可在 **设置 ▸ 选择** 中互换；按住修饰键时底部提示条显示当前模式并给出该类对象的快捷操作——元件可删除（Del）、成组（Ctrl+G）、解除成组（Ctrl+Shift+G），引脚可新建网络（N）、加入已有网络（J）、清除名称（Del）。成组现在支持“混选”：来自不同分组的选中元件会合并成一个新组，旧组自动整理、成员不足两个时解散。
- **快捷键对齐嘉立创EDA专业版。** 旋转默认 `Space`（`R` 亦可）、水平翻转 `X`、垂直翻转 `Y`（新增垂直翻转动作）、走线 `W`、重做 `Ctrl+Y`（`Ctrl+Shift+Z` 仍保留）；轻按空格旋转、按住空格拖动仍是平移。检查器里的“逆时针/顺时针”按钮改为图标固定居左、字号一致并垂直居中。
- **窄屏布局。** 手机/窄窗口下新增的命令放在菜单与网络抽屉里，底部工具栏不会被挤到重叠；选择提示条也会按宽度缩小文字、必要时隐藏快捷键标注（快捷键仍在悬停提示里）。

### 已知限制

回流高亮只在面包板和原理图视图绘制（PCB 视图不做电流可视化）；带动画的电路按帧内最后一次求解的电流显示；一个器件在同一网络上有多个引脚时，其电流在这些引脚间平均分配（视觉近似，KCL 仍成立）。

## 0.8.7 更新

- **文本框里的文字不再溢出。** 便签和文本框只按行基线截断，横向和最后一行会画到纸面/边框之外；现在按边框裁剪，滚动、缩放时都留在框内。
- **文本和图形成为真正的图层。** 便签、标注（文字、矩形、直线、圆、图片）在“层级”面板里各有自己的行，可单独选中、隐藏、上下移动；新增的 `layer` 位置让它们能放在任意两个元件层级之间——在面包板和原理图里，一个文本框可以压在这个元件之上、下一个元件之下，面板列表就是真实的层序（最上面在前）。
- **元件与装饰元素按同一套顺序响应点击。** 文字在元件之上时点击选中的是文字，在元件之下时仍选中元件；导线和引脚始终优先，不影响连线。
- **PCB 保留上下两档。** PCB 要经过铜层、焊盘、丝印多道绘制，所以那里的标注只能是“板下”或“板上”，不参与逐元件插层。隐藏的便签不绘制、不导出、不参与视图适配；粘贴便签恢复为可见。`.dez` 新增可选的便签 `hidden` 与 `layer` 字段，老文件的打开顺序不变。

## 0.8.6 更新

- **LED 按颜色导出。** 之前 SPICE 网表里所有 LED 共用同一个二极管模型（约 2.07 V），红/绿/蓝的压降差异在 ngspice 里全部丢失。现在按实时仿真器的颜色压降（红 1.8 V、橙 2.0 V、黄 2.1 V、绿 2.2 V、蓝/白 3.0 V）与 15 Ω 串联电阻，为每种颜色生成独立的二极管参数，导出的工作点与屏幕上看到的一致。
- **光敏导出为光敏电阻。** 以前固定写成 1 MΩ，与“Light”滑块无关；现在按 `1 MΩ × 10^(-3·light/100)` 导出，与仿真器同一条公式。
- **对拍表清零 BAD。** `--spice-xcheck` 的十三个电路现在十二个 `OK`、一个 `WARN`（二极管钳位相差 3.17%：固定 0.7 V 与指数结的模型形状差异）、零个 `BAD`。`tools/check_xcheck.py` 因此去掉了“已知 BAD”白名单，任何新的 `BAD` 都会让 CI 失败；`docs/SPICE_XCHECK.md` 已按新结果重新生成。

### 已知限制

二极管仍按固定 0.7 V 建模，与 ngspice 的指数结相差约 3%，对拍中标记为 `WARN` 而非 `BAD`。`--spice-xcheck` 需要本机 libngspice，CI 只覆盖 Linux；下载包本身不带 ngspice 库。

## 0.8.5 更新

- **SPICE 对拍终于给出真实数值。** `--spice-xcheck` 之前把 ngspice 的每个向量都读成时间轴：`ngGet_Vec_Info` 返回的是复用的结构体，指针存到循环之后再取已经失效，于是几个毫不相干的电路都显示同一个 0.5 V。现在每个向量在查询时立即拷贝，报告反映真实节点电压，`docs/SPICE_XCHECK.md` 已按新结果重新生成。
- **7805 的 SPICE 模型重新限压。** 导出的 B 源只做了“输入减 2 V”，没有按额定值封顶，9 V 输入会得到 7 V；现在用 `min(max(...))` 限到 5 V，与实时仿真器一致。
- **对拍电路本身修正。** 旧 fixture 在连续 `addPart()` 之间持有失效引用、导线端点写死导致所有引脚并成一个网、还把接地端当成观测点；现在按引脚 id 接线、同步导线端点，并为三极管/MOS/稳压器搭出真实电路。毫伏级节点改用绝对误差判定。
- **CI 增加两道门禁。** Linux 任务安装 `libngspice0` 后运行 `--spice-xcheck`，由新增的 `tools/check_xcheck.py` 检查（不允许 error 行、不允许所有向量值相同、BAD 只允许已知的模型差异）；0.8.4 新增的 `tests/mcp_attach_test.py` 也接入了 macOS/Linux 任务。

### 已知限制

LED 与光敏器件的 SPICE 导出仍是通用模型（LED 不分颜色、光敏用固定电阻），对拍表里这三行仍标记为 `BAD`，报告与检查器都按“已知模型差异”放行，模型标定留待后续版本。`--spice-xcheck` 需要本机有 libngspice，CI 只覆盖 Linux。

## 0.8.4 更新

- **MCP 现在连的是你打开的设计。** `designElectronics --mcp` 启动时先找正在运行的窗口：应用在有设计时把本地桥的端口和一次性令牌发布到用户配置目录，客户端读取记录、握手校验（协议号、应用名、进程号）后把工具调用转发过去，`get_design`、`add_part`、`simulate` 立刻作用在屏幕上那份设计里。上一版按“复制 MCP 配置”接上的 Claude Desktop、Cursor、WorkBuddy 等客户端看到的是一份空白文档，本版修复。
- **多窗口与退出都收得住。** 同时开多个窗口时附加最近使用的那个；窗口关闭时记录随之删除，不会留下指向空端口的旧记录；欢迎页还没有设计时不发布，避免把空文档当成你的工程。
- **独立模式不再冒充你的文档。** 没有窗口可连时服务器仍使用自己的内存设计，但 `get_design` 会返回 `"standalone": true` 并说明原因；私有设计一旦被改动就锁定，不会在中途被悄悄换成另一份设计，附加后掉线则明确报错而不是退回去。
- **两个新开关。** `--mcp --standalone` 永不连接窗口；`--mcp --attach` 没有窗口就拒绝启动，适合脚本和 CI。
- **文档与测试。** `docs/MCP.md` 新增“连接到已打开的应用”一节（各平台记录路径、行为边界、`DE_LIVE_DIR` 测试用变量）；新增 `tests/mcp_attach_test.py`，覆盖附加、独立、陈旧记录与 `--attach` 四种情况；README 与站点同步说明。

### 已知限制

欢迎页阶段（尚未打开或新建设计）不发布记录，此时启动的客户端仍工作在独立模式；同一会话内如果先修改了独立设计，之后打开的窗口不会中途接管。多窗口时按最近使用时间选择，不能手动指定。

## 0.8.3 更新

- **限宽提示框。** 元件长说明自动换行，浮层保持在窗口内，不再横跨屏幕；极小窗口放不下时以省略号收尾，检查器保留完整说明。
- **工具菜单中的仿真。** 启动/停止、重新开始和仿真详情集中到“工具 → 仿真”，底部快捷按钮保留；重启清理仿真临时状态，不修改项目或撤销历史。
- **原理图型号去重。** 符号已有型号时，外部仅显示 `U1`、`U2` 等引用名；电阻、电容数值保留，SVG 导出使用同一规则。
- **原理图点击走线。** 默认 `Alt+W` 进入走线模式，依次单击起点和终点并自动吸附引脚；右键或 `Esc` 退出，未完成的预览不会写入工程，每条导线可一次撤销。
- **空格旋转。** 原理图选中元件后轻按 `Space` 旋转，`Shift+Space` 反向；`Space+拖拽` 仍用于平移，`R` 旋转和用户自定义绑定优先规则保留。
- **关于界面精简。** 来源只保留一句 `Forked from …`，去掉重复声明；完整版权与许可仍可离线阅读。

### 已知限制

本版未修复可选 ngspice 后端已记录的向量数值映射异常，也未完成其数值对拍；不能将该后端输出作为精确电路分析依据。“工具 → 仿真”控制内置实时仿真器，并非 ngspice 图形分析入口。ngspice 共享库不随下载包分发。

## 0.8.2 更新

- **可调界面字号。** 在“视图 → 设置 → 外观”选择 12、14（默认）、16、18、20 档，即时生效并自动保存；窄窗口采用上下排列，保留可访问的重置按钮。
- **计算器可读性。** 调大色环电阻计算器的说明、标签和结果文字，取消为适应弹窗而自动缩字，仅在内容实际溢出时滚动。
- **统一引脚地址。** 等宽字体显示引脚编号，有子板使用 `BB1.T1.j1`，无子板使用 `BB1.j1`；保留内部 ID、连线规则与存档兼容性。
- **精简元件说明。** 整理 352 条中文元件说明的标点与短句衔接，保留参数、引脚、操作示例、安全提示和仿真限制。
- **关于与开源许可。** 明确本 fork 与上游来源，新增离线许可证及致谢阅读页；分发包携带 `CREDITS.md`、`LICENSE` 和 `THIRD_PARTY_NOTICES.md`。
- **中文优先文档与 Pages。** 主 README 和站点首页改为中文，英文说明保留；修正项目链接，并修复网页构建中对桌面 ngspice 入口的引用。

### 已知限制

可选 ngspice 后端仍存在已记录的向量数值映射异常和未完成的数值对拍，本版未修复，不能将其输出作为精确电路分析依据。内置实时仿真器保持原有路径；ngspice 共享库不随本次下载包分发。

下方保留历史版本说明。

## What's new in 0.8.1

- **Redrawn resistor preview.** The colour-code calculator now shows a compact axial resistor with rounded shoulders, a narrower waist, metallic leads and shaded colour bands that follow the body contour.
- **Cleaner calculator layout.** Circular colour swatches, side-by-side resistance and tolerance fields on wider layouts, and a separate result panel replace the old flat block layout. The standalone tool no longer shows an unnecessary scrollbar, and its content scales to the available window height.
- **Simpler start screen.** Removed the project-file/upload footer text from the welcome screen in both English and Chinese.
- **Visual regression capture.** The screenshot command accepts `--sheet colorcode`; four-band and six-band layouts were captured and visually checked in addition to the self-tests.

## What's new in 0.8

- **Optional ngspice precision analysis.** Desktop builds can load libngspice at runtime for `.tran`, `.ac` and `.dc` analysis without changing the existing real-time simulator.
- **SPICE export improvements.** Exported netlists cover passive parts, semiconductor models, regulators, switches, board rails, analysis directives and skipped-model diagnostics.
- **SPICE CLI and regression checks.** Use `--spice-run` for CSV analysis output and `--spice-xcheck` to compare supported circuits with the built-in simulator.
- **Colour-code tools.** Calculate resistor bands, capacitor markings and component labels from the Tools menu.

See [docs/NGSPICE.md](../docs/NGSPICE.md) for runtime library setup and platform limitations.

## What's new in 0.7

- **Pictures on the design.** Paste a screenshot with Ctrl+V, drop an image file on the window, or use the new **Picture** button: PNG, JPEG, GIF (first frame), BMP, WebP, PSD and SVG. Drag a corner or an edge to resize (Shift keeps the proportions), drag the handle above the picture to rotate it (Shift snaps to 15°). The inspector adds a backdrop for transparent pictures, a solid or dashed frame in four widths and the stroke palette, the rotation and "original proportions". SVG stays sharp at every zoom.
- **Pictures travel with the project.** Each picture is stored once, by its content, inside the `.dez` file, in its own format; copy and paste carries it along, and undo never keeps extra copies. Up to 20 MB per picture; anything over 4096 px on its longest side (a 48 MP phone photo included) is scaled down on import, and the app says so. AVIF, HEIC and JPEG XL are not supported yet.
- **Point text and text boxes.** As in Photoshop: click with the text tool for point text whose frame hugs the words and only breaks where you press Enter; drag for a text box of fixed size that wraps. Both open for typing straight away, placeholder selected. Switch between them in the inspector; text from older files loads as a text box, unchanged.
- **Edit text where it is.** Double-click any text annotation to type on the canvas — Enter or a click elsewhere keeps the change (one undo step), Esc throws it away. Text can be set in the regular or the monospaced face.
- **Stroke widths and an easier grab.** Rectangles, lines and circles come in thin, medium, thick and extra thick. A stroke is grabbable 10 px either side, and with a drawing tool still active a press on an existing shape moves or resizes it instead of starting a new one — including a frame drawn around a chip.
- **Text fields behave like text fields.** Select with the mouse (drag, double-click a word) or Shift+arrows, Ctrl+A, cut, copy and paste over a selection — everywhere in the app, Chinese included.
- **Fixes.** Markup placed on a breadboard can be clicked again (the breadboard used to win every click); moving a text box no longer stretches it; a dropdown taller than the window scrolls instead of flashing open and picking whatever was under the pointer; the stack panel's eye icon is a softer outline.

Older versions open 0.7 projects without their pictures; everything else is unchanged.
## What's new in 0.6

- **Draw on the design.** Rectangle, line, circle and text tools in the toolbar, with a neutral palette, solid or dashed strokes and a text box with its own size. Markup sits above the board and below the components, so a box around a circuit never hides a pin, and it is saved in the project without ever becoming copper: no nets, no ratsnest, no Gerber.
- **A sidebar that stacks components, not layers.** The Stack panel (formerly Layers) lists one row per level: move a level up or down, select two or more parts and group them so they share one level, ungroup them again. Groups cannot nest, and a group moves as one block. The panel no longer exposes the renderer's layers — copper, silkscreen and pads are implementation details.
- **Wires behave like objects.** Left-drag a wire to move the whole run; the middle button adds a bend and dragging it bends the wire; the middle button on a bend removes it. Double-click still adds a bend. Thin traces now win the hit test over the component behind them, and an end that is actually connected no longer shows the red "unconnected" dot.
- **Your colour stays put.** New wires reuse the last colour you picked in that view; breadboard, schematic and PCB each remember their own, across restarts. Autorouting, pasting and undo never overwrite the memory.
- **Settings are a file you can read.** Preferences moved to `config.toml`, with comments and unknown keys preserved when the app writes. An old `settings.json` is migrated once and kept as `settings.json.bak`; a damaged file falls back to the backup and says so.
- **Shortcuts and mouse buttons are yours.** View ▸ Settings maps 16 actions and the middle/right/space-drag slots. Conflicts ask before replacing, each row resets on its own, and the whole section has a confirmed "restore defaults". Changes apply immediately and survive a restart.
- **A first screen instead of a surprise.** Launching now asks whether to open a project or start a new one, with an offer to restore unsaved work. A new project is a single HUST EIC lesson breadboard with nothing plugged in.

The project format is version 3 (parts gained an optional `group`); version 1 and 2 files still open, with no markup or groups.

## What's new in 0.5.2

- **Chinese paragraphs wrap properly.** The text wrapper only broke lines at spaces, and Chinese has almost none, so it treated a whole sentence as one word: every line stopped early and left a ragged gap on the right. The About box and the part descriptions showed it worst. Lines now fill to the edge, and a comma or full stop never lands alone at the start of a line. English wraps exactly as before.
- **The Chinese reads like Chinese.** 242 strings were rewritten: no em-dashes standing in for full stops, no semicolons between clauses, no hedging. Shorter sentences, plainer wording.

## What's new in 0.5.1

- **A fraction of the download.** The two bundled fonts carried about 21 000 hanzi each and made up 40 MB of every package. They now ship as subsets — Latin, Greek, punctuation and arrows, box drawing, kana, and the 6 763 everyday hanzi — so the downloads drop from 25/28/24 MB to 9/12/8 MB (Linux/macOS/Windows), a 65% cut. Nothing looks different: the outlines and hinting are untouched, and the subset still holds more than twice the characters the interface can draw.
- **Rare characters still render.** Anything outside the subset — traditional Chinese, an uncommon name, a Japanese kanji — is drawn by the system font: Microsoft YaHei on Windows, PingFang on macOS, Noto CJK on Linux. The web and mobile builds have no system fonts to fall back on; `tools/subset_fonts.py --set gbk` rebuilds the fonts with the wider repertoire.

## What's new in 0.5

- **中文界面.** The whole app — menus, toolbar, inspector, dialogs, simulation warnings, design-rule messages, the Arduino interpreter's errors and the AI panel — now speaks English and Simplified Chinese. Switch under **View ▸ Language**; the choice is remembered, and a first launch follows your system language.
- **A format, not a second language baked in.** Every string is a key in `i18n/*.json`, compiled into the binary so the web and mobile builds carry both languages with nothing extra to ship. Drop `i18n/xx.json` next to the executable and a new language appears in the menu — no rebuild, no code change.
- **The parts library too.** All 352 part types are translated — names, categories, property labels and the long notes for the 74xx/CD4000 logic, the boards and the modules — while a design's own text (labels, notes, values like `470Ω` or `Yellow`) stays exactly as you wrote it. A design made in one language opens identically in the other.
- **Authoring tools.** `designElectronics --export-i18n ./i18n` writes a complete template, including the part-library keys a source scan cannot see; `tools/i18n_check.py --strict`, now part of CI, catches a missing key, a mismatched `{0}` count and keys nobody uses.
- **A Chinese README and landing page** — [README.zh-CN.md](https://github.com/LeonhardtHUST/ProtoVirtuo/blob/main/README.zh-CN.md) · [中文介绍](https://leonhardthust.github.io/ProtoVirtuo/zh/).

## What's new in 0.4

- **Your own components.** Import a `.dezpart` model — name, datasheet, pins, internal connections, silkscreen, a drawing for each view and the simulation model — and it joins the parts bin under **Custom** for every project, not just the one you imported it in. Export any part, built-in ones included, to start from something that already looks right. [Format reference](https://github.com/LeonhardtHUST/ProtoVirtuo/blob/main/docs/PART_MODELS.md).
- **Add a chip from its datasheet.** Paste a short block (`[74HC03]`, `package = DIP-14`, `pins = 1A 1B 1Y …`) and the app builds the package, the pads, the schematic box and the silkscreen for you — no drawing required.
- **Ask an AI to do it.** Five new MCP tools (`list_part_models`, `get_part_model`, `import_part_model`, `export_part_model`, `delete_part_model`) manage the library from an assistant, and an imported part is usable with `add_part` immediately.

## What's new in 0.3

- **HUST EIC Lesson breadboard.** One carrier plate holding four SYB-120 style 700-point tiles, laid out like the boards in the lab. Each tile has two five-row fields split by the central channel — a column's five holes are one net, the two fields are not joined — and a segmented power row along each long edge: ten five-hole blocks wired as three nets (blocks 1-3, 4-7, 8-10). Parts snap into the holes, and the hole ids carry the tile number (`1j1`…`4j60`, edge rows `1u1`…`4u50` and `1l1`…`4l50`).
- **The lab ICs.** **74HC03** quad open-drain NAND (pulls low or lets go — add a pull-up, it does wired-AND), **CD40192** BCD up/down counter with preset, reset and carry/borrow that pulse for the half clock cycle at the terminal count, so `CARRY` clocks the next package directly, and **HG5532** dual low-noise audio op-amp. Each comes with its datasheet link, aliases and a schematic symbol, and the 555 timer now answers to `NE555` in the part search.
- **Chips line up with the holes.** Every hole on the lesson breadboard sits on the 0.1 inch grid, so a DIP dropped on the grid lands all its legs in holes instead of straddling them.

## What's new in 0.2.1

- **AI tab — build circuits by chatting.** Describe a circuit and the AI tool you already have (**Claude Code**; Codex and Gemini CLI experimental; or any custom command) builds it live in the open design: parts, breadboard placement, wiring, Arduino sketches and a simulation check. Every change is undoable, the agent may only use designElectronics' tools, and it runs on your own AI account.

## What's new in 0.2

- **Program your boards.** Write an Arduino sketch for an Uno, ESP32, Pico, STM32 and more. It runs in the simulator with the executing line highlighted and a Serial Monitor, and uploads to the real board through arduino-cli / Arduino IDE 2.
- **Videos and GIFs for social media.** File ▸ Export ▸ Video or GIF records the running circuit as Reels/Shorts/TikTok (9:16), Instagram posts (4:5), square or YouTube (16:9), including a tour through breadboard, schematic and PCB.
- **Embed circuits in blogs.** File ▸ Embed in a Website gives you an `<iframe>`; readers can switch views and run the simulation. The design travels inside the link — nothing is uploaded.
- **Web app.** The whole editor also runs in the browser.
- **Layers panel**, **version history with optional GitHub sync**, an **MCP server for AI assistants**, 20 more boards (Raspberry Pi 5/4/3/Zero, Arduino Mega/Due/Uno R4…), true-to-size parts and many simulator fixes.

## Download

| System | File |
| --- | --- |
| macOS 11+ (Apple Silicon and Intel) | `designElectronics-macOS.zip` |
| Windows 10/11 (64-bit) | `designElectronics-Windows-x64.zip` |
| Linux x86_64 (glibc 2.35+, X11 or Wayland) | `designElectronics-Linux-x86_64.tar.gz` |

## First launch

These builds aren't code-signed yet, so your system will ask before opening them the first time.

- **macOS:** unzip, move `designElectronics.app` to Applications, then **right-click ▸ Open ▸ Open**. If macOS says the app is damaged, run `xattr -dr com.apple.quarantine /Applications/designElectronics.app` once.
- **Windows:** unzip and run `designElectronics.exe`. If SmartScreen appears, click **More info ▸ Run anyway**. Keep the `assets` folder next to the exe.
- **Linux:** `tar xzf designElectronics-Linux-x86_64.tar.gz && ./designElectronics/designElectronics`.

Start with **File ▸ Examples** (555 blinker, ESP32 blink, Raspberry Pi LED…) or the [quick start](https://leonhardthust.github.io/ProtoVirtuo/#quickstart).

GitHub sync is available in the macOS and Linux builds; Windows builds have local version history only for now.
