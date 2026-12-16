<p align="center"><img src="docs/assets/video/555-blinker.gif" width="720" alt="ProtoVirtuo 仿真器中的 555 定时器闪烁 LED"></p>

# ProtoVirtuo

**免费、离线的面包板 / 原理图 / PCB 设计与仿真工具。** 支持桌面端、手机和平板浏览器。

> Forked from [rORrEtboLt/designElectronics](https://github.com/rORrEtboLt/designElectronics) by Nesara Hippla. Licensed under MIT. 详见 [CREDITS.md](CREDITS.md) 与 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

- **实物接线仿真** 默认使用 [SYB-500](docs/SYB-500.md)，可在“视图”菜单启用原理图与 PCB。
- **实时仿真**：555、LED、逻辑器件、仪表以及 Arduino / ESP32 草图。
- **免费、离线、无需账号**：项目保存为可分享的 `.dez` 文件。

**[▶ 浏览器试用](https://LeonhardtHUST.github.io/ProtoVirtuo/app/)** · [项目文档与截图](https://LeonhardtHUST.github.io/ProtoVirtuo/) · [中文介绍](https://LeonhardtHUST.github.io/ProtoVirtuo/zh/)

英文说明：[README.en.md](README.en.md)

## 下载

[macOS](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-macOS.zip) / [Windows x64](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-Windows-x64.zip) / [Linux x86_64](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-Linux-x86_64.tar.gz)

完整版本与校验信息见 [Releases](https://github.com/LeonhardtHUST/ProtoVirtuo/releases)。
未签名构建在 macOS 首次打开需右键选择“打开”，Windows 需选择“更多信息 → 仍要运行”。
网页版与移动端构建状态见 [docs/PAGES.md](docs/PAGES.md)（Pages 部署指南）。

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

打开示例：`File ▸ Examples`，或运行 `ProtoVirtuo examples/LED_with_battery.dez`。iOS / Android 构建路径见 [docs/BUILDING.md](docs/BUILDING.md)。

### AI 助手（MCP）

```sh
claude mcp add ProtoVirtuo -- "$PWD/build/ProtoVirtuo.app/Contents/MacOS/ProtoVirtuo" --mcp
```

Claude Code、Codex、Gemini CLI、Cursor 等客户端可通过 MCP 搜索元件、布线、仿真、自动布线、DRC 和导出。应用开着设计时，`--mcp` 会直接连到那个窗口，改动落在你屏幕上的设计里；没开应用时它用自己的内存设计。详见 [docs/MCP.md](docs/MCP.md)。

### 自测

```sh
./build/ProtoVirtuo --selftest
```

## 使用与功能

新建工程默认只显示实物面包板。仿真按实际插孔、接触的引脚和面包板导线计算。若要联动其他视图，在 **视图 ▸ 启用原理图和 PCB** 打开工程开关。关闭开关会保留另外两个视图的内容。

**文件 ▸ 示例 ▸ 仪器实验台** 提供已接线的示例。点击“仿真”，示波器 CH1 显示 1 kHz、4 Vpp 正弦波，CH2 通过探针测量 2 V 直流。双击仪器或在检查器中点击“打开仪器面板”。右击引脚选择“连接探针”，再从探针的 LEAD 插孔拖出导线。测量电压时还要连接仪器的 GND。

- [Tektronix TBS1052B](docs/TBS1052B.md) 支持双通道测量、量程和时基调节、边沿触发、单次采集和波形保持。
- [UNI-T UTP1306](docs/UTP1306.md) 支持恒压、恒流、过压和过流保护，可保存三组预设。
- [SIGLENT SDG1032X](docs/SDG1032X.md) 可分别设置两路输出，支持正弦、方波、三角波和自定义采样点。

使用多视图时，可按以下步骤制作 PCB。

1. 在面包板视图拖放元件并连接引脚，点击“仿真”运行电路。
2. 在原理图视图整理符号，把飞线转换为导线。
3. 在 PCB 视图设置板框、摆放封装、自动布线并运行 DRC。
4. 通过“文件 ▸ 导出”输出 Gerber、BOM、网表、SPICE、SVG、PNG 或视频/GIF。

支持多种常用元件、开发板、传感器、显示器件和自定义 `.dezpart` 模型；提供撤销/重做、复制粘贴、版本历史、可选 GitHub 同步、Arduino 草图解释器、网页嵌入和 AI 标签页。项目为 C++17 + SDL3 构建，详细功能列表见 [README.en.md](README.en.md)。

### 字号、引脚与快捷键

在 **视图 ▸ 设置 ▸ 外观 ▸ 界面字号** 选择 12、14（默认）、16、18 或 20，立即生效并保存为 `config.toml` 的 `appearance.font_size`；控件随文字调整，不改变电路尺寸。色环计算器保持字号，内容放不下时滚动。元件型号、阻值、容值等丝印使用等宽字体并随元件值同步更新。快捷键和鼠标按键可在设置中修改，面板会显示可用引脚与连接状态。

原理图中按 `W` 进入走线模式，依次单击起点和终点，引脚会自动吸附；右键或 `Esc` 退出。选中元件后轻按 `Space` 旋转，`Shift+Space` 反向旋转，`R` 也可以旋转；按住 `Space` 加拖拽仍用于平移。常用快捷键按嘉立创EDA专业版对齐：`X` 水平翻转、`Y` 垂直翻转、`Ctrl+Y` 重做（`Ctrl+Shift+Z` 仍可用），所有键位都可在设置中修改。

顶部 **工具 ▸ 仿真** 集中提供启动/停止、重新开始和仿真详情；底部仿真按钮仍可使用。

### 选择与批量操作

- **列表**（层级面板）：普通单击只选中该行；**Ctrl 单击**任意多选或取消；**Shift 单击**从上次单击的位置连续选择。元件、导线、便签和标注都适用。
- **画布**：默认 **Ctrl+单击选元件、Shift+单击选引脚**，可在 **工具 ▸ 设置 ▸ 选择** 中互换。按住修饰键时画布底部会提示当前模式（**元件选择** / **引脚选择**）；单击对象加入或移出选择，选中引脚时点元件会选中其父元件，反之亦然。
- **提示条快捷操作**（按钮旁标注快捷键；窄屏自动缩小或省略标注）：
  - 元件：**删除**（Del）、**成组**（Ctrl+G）、**解除成组**（Ctrl+Shift+G）。成组会把来自不同分组的选中元件合并成一个新组：旧组留下的成员自动整理，少于两个成员时自动解散。
  - 引脚：**新建网络**（N，跳到网络面板并命名）、**加入网络**（J，选择已有命名网络）、**清除名称**（Del，移除所选引脚的逻辑网络名）。

### 网络、回流与带电操作

- **网络命名**：右侧 **网络** 页签列出设计中的网络。点 **选择引脚** 后在画布上点选引脚，输入名称并 **建立网络**，这些引脚即使没有导线也逻辑相连；已有网络可重命名或清除名称。名称大小写不敏感，与 GND/VCC 符号同名时自动合并，并随 `.dez` 保存（文件格式版本 4）。
- **面包板自动布线**：面包板视图工具栏 **自动布线**（或 **布线 ▸ 面包板自动布线**）为所有尚未连通的连接生成 90° 跳线，按网络着色并绕开元件、引脚和已有导线；手工画的导线保留，上一次自动生成的导线会重新排布。
- **回流分析**：仿真时在 **网络** 页签选中网络并打开 **回流分析**（或工具栏 **回流**），画布用发光导线和流动圆点标出电流流向 GND 的支路，最大支路加粗并标注电流值；状态条给出总回流电流和最大支路。网络内部按导线长度分流，并联路径不会“全有全无”。
- **带电操作**：工具栏 **带电**（或 **工具 ▸ 仿真 ▸ 带电操作**）让仿真在编辑时保持运行——接线、移动元件或按开关时电压、发光和回流高亮持续更新（约每秒 5 次），短路和过载仍会在状态条中提示。

## 仿真边界

可选 ngspice 精度分析支持 `.tran`、`.ac`、`.dc` 等模式；内置实时仿真仍是默认路径。请阅读 [docs/NGSPICE.md](docs/NGSPICE.md) 了解安装、兼容性与已知边界；本项目不宣称数值或精度问题已全部修复。

## 参与贡献

欢迎提交本仓库的 [Issues](https://github.com/LeonhardtHUST/ProtoVirtuo/issues) 与 [Pull Requests](https://github.com/LeonhardtHUST/ProtoVirtuo/pulls)，见 [CONTRIBUTING.md](CONTRIBUTING.md) 与 [CLA.md](CLA.md)。

## 品牌与兼容状态

- 用户可见名称：**ProtoVirtuo**（本地界面、平台启动器与文档使用该名称）。
- 保留不改：`.dez` / `.dezpart` 扩展名、旧工程 `format: designElectronics` 读取兼容、MCP 工具名、`DE_*` / `PV_*` 环境变量、用户数据目录（首次启动自动从旧目录复制）、桥接协议字段。
- 待授权远端迁移：GitHub 仓库名、Pages 与分享 URL、Releases 资产文件名。详见 [docs/BRAND_RENAME.md](docs/BRAND_RENAME.md) 与 [docs/BUILDING.md](docs/BUILDING.md)。

## 许可与致谢

代码采用 MIT，原作者 Nesara Hippla，见 [LICENSE](LICENSE)、[CREDITS.md](CREDITS.md) 和 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。字体及第三方组件的许可证随仓库分发；字体文件位于 `assets/fonts/`。

- Sarasa Gothic SC：Renzhi Li（Belleve Invis），SIL OFL 1.1。
- JetBrains Maple Mono：Space Time，基于 JetBrains Mono 与 Maple Mono，SIL OFL 1.1。
