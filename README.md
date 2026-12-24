# ProtoVirtuo

ProtoVirtuo 是一款免费的电路设计与仿真工具。你可以在桌面端或手机、平板浏览器里搭建面包板电路、绘制原理图和设计 PCB。

![ProtoVirtuo 1.1.0 中的 SDS824X HD 四通道示波器实测界面](docs/assets/img/scope.webp)

> 本项目源自 Nesara Hippla 的 [rORrEtboLt/designElectronics](https://github.com/rORrEtboLt/designElectronics)，ProtoVirtuo 整体采用 GPL-3.0-only。详见 [CREDITS.md](CREDITS.md) 和 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

- 新建工程默认使用 [SYB-500](docs/SYB-500.md) 面包板，按实际接线仿真。要在多个视图间共享连接，请在“视图”菜单中启用原理图和 PCB。
- 启动实时仿真，观察 555 定时器如何让 LED 闪烁，用仪表测量电压，或测试逻辑器件和 Arduino、ESP32 草图。
- 无需注册账号即可离线使用。分享工程只需发送一个文件。默认扩展名为 `.pvt`，旧版 `.dez` 文件也能打开。

**[▶ 浏览器试用](https://LeonhardtHUST.github.io/ProtoVirtuo/app/)** / [项目文档与截图](https://LeonhardtHUST.github.io/ProtoVirtuo/) / [中文介绍](https://LeonhardtHUST.github.io/ProtoVirtuo/zh/)

[English](README.en.md)

## 下载

**1.4.0** 在 AI 面板中新增 MCP 标签页，可复制手动配置，或发送引导提示词临时为当前对话启用 MCP；同时修复 Windows 下 pnpm/npm 安装的 AI 助手启动失败。详见 [MCP 指南](docs/MCP.md)。

[macOS](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-macOS.zip) / [Windows x64](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-Windows-x64.zip) / [Linux x86_64](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-Linux-x86_64.tar.gz)

各版本的下载链接和校验信息见 [Releases](https://github.com/LeonhardtHUST/ProtoVirtuo/releases)。
这些安装包尚未签名。首次运行时，macOS 用户请右键单击应用并选择“打开”，Windows 用户请选择“更多信息 → 仍要运行”。
网页版和移动端的构建状态见 [Pages 部署指南](docs/PAGES.md)。

## 构建与运行（桌面）

需要 CMake ≥ 3.20、C++17 编译器、SDL3 与 SDL3_ttf。详见 [docs/BUILDING.md](docs/BUILDING.md)。

```sh
# macOS
brew install cmake sdl3 sdl3_ttf
# Debian/Ubuntu
sudo apt install build-essential cmake libsdl3-dev libsdl3-ttf-dev

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel

# macOS
open build/ProtoVirtuo.app
# Linux
./build/ProtoVirtuo
# Windows (PowerShell)
.\build\Release\ProtoVirtuo.exe
```

从“文件 ▸ 示例”（`File ▸ Examples`）打开示例，或运行 `ProtoVirtuo examples/LED_with_battery.dez`。如需构建 iOS 或 Android 版，请参阅 [构建指南](docs/BUILDING.md)。

### 虚电连接（VEP）

想在两个工程之间传输电信号，可以先试试 [Python SDK 的双工程示例](sdk/vep/README.md)。一个工程提供 5 V 电源，另一个接 50 Ω 电阻。电源内阻和虚电线的特性阻抗都是 50 Ω。经过 10 μs 的仿真时间，负载两端的电压升到 2.5 V。

在桌面版元件库中搜索 VEP，放置虚电端子或共参考端的虚电二端口网络。从虚电引脚引出的第一根线默认画成自由曲线。接好信号线和回线后，打开 **工具 ▸ 虚电连接** 查看端口 ID 和读数。

![实测端子输出 2.5 V，向负载提供 50 mA，旁边的二端口保持开路](docs/assets/img/vep.webp)

单个工程可直接用 [MCP 工具 vep](docs/MCP.md#virtual-electrical-ports) 驱动。外部程序可通过网关使用 Unix 套接字、回环 TCP 或 HTTP(S) 流。保存工程后再打开，端子会保持开路，直到重新连接。虚电元件不占 PCB 焊盘，也不列入物料清单。接线方法、协议字段和故障处理见 [VEP/1 手册](docs/VIRTUAL_ELECTRICAL_PROTOCOL.md)。

### AI 助手（MCP）

以下命令在 macOS 上为 Claude Code 添加 ProtoVirtuo。

```sh
claude mcp add ProtoVirtuo -- "$PWD/build/ProtoVirtuo.app/Contents/MacOS/ProtoVirtuo" --mcp
```

Claude Code、Codex、Gemini CLI 和 Cursor 等客户端可以通过 MCP 搜索元件、接线、运行仿真、自动布线、执行设计规则检查（DRC）和导出文件。

如果应用中已打开工程，`--mcp` 会连接到对应窗口。助手的改动会直接显示在当前工程中。应用未启动时，助手会在内存中单独编辑工程。详见 [MCP 指南](docs/MCP.md)。

助手会根据工程状态和工具结果提示下一步，例如用 `measure` 核对 LED 闪烁频率。支持 MCP Prompts 的客户端还可以按需选择 [8 个领域工作流](docs/AGENT_DISCOVERY.md)。

### 自测

```sh
./build/ProtoVirtuo --selftest
```

## 使用与功能

新建工程只显示面包板。仿真器根据引脚插入的孔位、引脚之间的接触和面包板上的导线判断哪些元件相连。选择 **视图 ▸ 启用原理图和 PCB** 即可联动三个视图。关闭此选项后，原理图和 PCB 的内容仍会保留。

打开 **文件 ▸ 示例 ▸ 仪器实验台**，电路已经接好。点击“仿真”，示波器 CH1 会显示 1 kHz、4 Vpp 的正弦波，CH2 通过探针测得 2 V 直流电压。

双击仪器，或在检查器中点击“打开仪器面板”，即可调节仪器。要添加探针，请右键单击引脚，选择“连接探针”，再从探针的 LEAD 插孔拖出导线接到仪器输入端。测量电压时还需连接仪器的 GND。

- [SIGLENT SDS824X HD](docs/SDS824X-HD.md) 可同时采集四路波形。打开同名示例，就能比较正弦波、方波、电源电压和分压结果。
- [Tektronix TBS1052B](docs/TBS1052B.md) 支持双通道测量、量程和时基调节、边沿触发、单次采集和波形保持。
- [UNI-T UTP1306](docs/UTP1306.md) 支持恒压、恒流、过压和过流保护，可保存三组预设。
- [SIGLENT SDG1032X](docs/SDG1032X.md) 可分别设置两路输出，支持正弦、方波、三角波和自定义采样点。

![SDS824X HD 示例的信号源、示波器、电源与分压电阻](docs/assets/img/bench.webp)

更多接线和仪器操作见[实验台指南](docs/BENCH_WORKSPACE.md)。要把面包板电路做成 PCB，请先启用原理图和 PCB 视图。

1. 在面包板视图拖放元件并连接引脚，点击“仿真”运行电路。
2. 在原理图视图整理符号，把飞线转换为导线。
3. 在 PCB 视图设置板框、摆放封装、自动布线并运行 DRC。
4. 通过“文件 ▸ 导出”输出 Gerber、BOM、网表、SPICE、SVG、PNG 或视频/GIF。

元件库包含常用元件、开发板、传感器和显示器件，也可以导入自定义 `.dezpart` 模型。编辑时可撤销、重做、复制和粘贴。每次保存都会在本地留下一个版本，也可选择同步到 GitHub。

ProtoVirtuo 使用 C++17 和 SDL3 开发，内置 Arduino 草图解释器和 AI 标签页，支持将电路嵌入网页。完整功能列表见 [英文说明](README.en.md)。

### 字号、引脚与快捷键

在 **视图 ▸ 设置 ▸ 外观 ▸ 界面字号** 中选择 12、14（默认）、16、18 或 20。字号立即生效，并保存到 `config.toml` 的 `appearance.font_size`。控件随文字缩放，电路尺寸保持不变。色环计算器沿用所选字号，内容超出面板时可滚动查看。

元件型号、阻值和容值等丝印使用等宽字体，修改元件值后会同步更新。面板会列出可用引脚及其连接状态。

在原理图中按 `W` 进入走线模式，依次单击起点和终点。导线端点会自动吸附到引脚。单击鼠标右键或按 `Esc` 退出。

选中元件后，轻按 `Space` 或 `R` 旋转，按 `Shift+Space` 反向旋转。按住 `Space` 拖动可平移画布。与嘉立创 EDA 专业版一样，`X` 水平翻转，`Y` 垂直翻转，`Ctrl+Y` 重做（也可用 `Ctrl+Shift+Z`）。所有快捷键和鼠标按键都可以在设置中修改。

在 **工具 ▸ 仿真** 中可以启动、停止或重新开始仿真，也可以查看仿真详情。底部的仿真按钮同样可用。

### 选择与批量操作

- 在**层级面板**中，单击只选中当前行。按住 **Ctrl** 单击可逐行添加或取消选择，按住 **Shift** 单击可选中从上次单击处到当前行的所有行。这些操作适用于元件、导线、便签和标注。
- 在**画布**上，默认按住 **Ctrl** 单击选元件，按住 **Shift** 单击选引脚。可在 **视图 ▸ 设置 ▸ 选择** 中互换这两个键。按住相应按键时，底部提示条会显示“元件选择”或“引脚选择”。再次单击可取消选择。在元件选择模式下，单击引脚会选中所属元件。在引脚选择模式下，可单独选择元件上的引脚。
- **提示条**上的按钮可直接执行批量操作。按钮旁会显示快捷键，窄屏下会缩小或隐藏标注。
  - 选中元件后，可按 Del 删除、Ctrl+G 成组、Ctrl+Shift+G 解除成组。即使选中的元件分属不同组，成组后也会合并为一个新组。原组会自动整理，剩余成员不足两个时自动解散。
  - 选中引脚后，按 N 可在网络面板中新建网络并命名，按 J 可加入已有的命名网络，按 Del 可清除所选引脚的逻辑网络名。

### 网络、回流与带电操作

- **网络命名**　打开右侧的“网络”页签，点击“选择引脚”，在画布上选好引脚，输入名称后点击“建立网络”。仅使用面包板时，同名引脚仍需实际接线。启用原理图和 PCB 后，同名引脚即使没有导线也会逻辑相连。网络名称不区分大小写，与 GND 或 VCC 符号同名时会自动合并。可以重命名网络或清除名称。名称随 `.pvt` 或 `.dez` 文件保存（原生格式 v4 和 v5）。
- **面包板自动布线**　点击面包板工具栏的“自动布线”，或选择 **布线 ▸ 面包板自动布线**。程序会为尚未连通的连接生成直角跳线，按网络着色，并绕开元件、引脚和已有导线。再次运行时，只重新排布自动生成的导线，保留手工接线。
- **回流分析**　仿真时，在“网络”页签中选中网络，打开“回流分析”或点击工具栏的“回流”。高亮导线标出通往 GND 的支路，圆点沿电流方向移动。电流最大的支路会加粗并标出电流值。状态条显示总回流电流和最大支路。网络内有多条并联路径时，电流按导线长度分配。
- **带电操作**　点击工具栏的“带电”，或选择 **工具 ▸ 仿真 ▸ 带电操作**，即可边仿真边编辑。接线、移动元件或拨动开关时，电压、发光效果和回流高亮约每秒更新 5 次。状态条仍会提示短路和过载。

## 仿真边界

默认使用内置实时仿真器。桌面版还可选用 ngspice 做精度分析，支持 `.tran`、`.ac`、`.dc` 等模式。仿真结果仍可能存在数值和精度问题。安装方法、兼容性和已知限制见 [ngspice 指南](docs/NGSPICE.md)。

## 参与贡献

可通过 [Issues](https://github.com/LeonhardtHUST/ProtoVirtuo/issues) 报告问题，或提交 [Pull Requests](https://github.com/LeonhardtHUST/ProtoVirtuo/pulls)。参与前请阅读 [贡献指南](CONTRIBUTING.md) 和 [贡献者许可协议](CLA.md)。

## 品牌与兼容状态

- 应用界面、平台启动器和文档统一使用 **ProtoVirtuo**。
- 仍支持 `.dez` 工程和 `.dezpart` 元件文件，并可读取标记为 `format: designElectronics` 的旧工程。MCP 工具名、`DE_*` 和 `PV_*` 环境变量、用户数据目录及桥接协议字段保持兼容。首次启动时，程序会自动从旧目录复制用户数据。
- GitHub 仓库、Pages 地址、分享链接和发布包文件名均已改用 ProtoVirtuo。更名前的 0.8.x 发布包保留原名。详见 [更名记录](docs/BRAND_RENAME.md) 和 [构建指南](docs/BUILDING.md)。

## 许可与致谢

原作者为 Nesara Hippla。ProtoVirtuo 整体采用 GPL-3.0-only，详见 [LICENSE](LICENSE)、[CREDITS.md](CREDITS.md) 和 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。仓库附有字体和第三方组件的许可证。字体文件位于 `assets/fonts/`。

- Sarasa Gothic SC：Renzhi Li（Belleve Invis），SIL OFL 1.1。
- JetBrains Maple Mono：Space Time，基于 JetBrains Mono 与 Maple Mono，SIL OFL 1.1。

## 自有新增部分的许可

自有程序代码及相关材料采用 [LyPL-NA v1](LICENSE-LyPL.md)，适用范围及单独许可材料见 [NOTICE-LyPL.md](NOTICE-LyPL.md)。 组合作品仍按其适用的 [GPLv3](LICENSE) 条款分发，上游及第三方授权和此前的有效授权保留。
