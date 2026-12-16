# TBS1052B 的 Function 菜单

## 操作与资料

按面板上的 **Function**，以屏幕右侧五枚软键操作。菜单中的数值用 Multipurpose 旋钮调整。出现选择列表后转动旋钮，再按下旋钮确认。再次按 Function 回到功能列表。

手册指用户提供的 TBS1000B 系列用户手册 077-0886-02 Rev A 的印刷页码。固件版本和校验值见 [TBS1052B 操作依据](TBS1052B.md)。本页还对照 V4.06 内置英文帮助、菜单符号和 [Tektronix 系列数据表](https://download.tek.com/datasheet/TBS1000B-Series-Oscilloscope-Datasheet-3GW300046.pdf) 中非 EDU 功能的屏幕图。固件证据为静态资料，无法验证具体分支是否由真机执行。

| 功能 | 手册 | 固件内置帮助（newen） | 画面依据 |
| --- | --- | --- | --- |
| Limit Test | 51、88 | FunctionLimitTest、LimitTestSetupTemplate、LimitTestCompareTo、LimitTestStopAfterConditions、LimitTestActionOnViolation | 波形上叠加白色模板，左下角 Total、Pass、Fail |
| Data Logging | 50、88 | FunctionDataLogging | 启停、信号源、时长、目录、返回 |
| Counter | 81、88 | FunctionCounter | 双行独立频率读数及两路触发电压 |
| TrendPlot | 88、101 | FunctionTrendPlot | 一或两个图区，各自显示最小值、最大值、平均值 |

### Limit Test

在 **Template Setup** 选择信号源，调整 V Limit 和 H Limit，再按 Apply Template。垂直容差以信号源的每格电压换算，水平容差按十格屏宽换算。用第五键翻页可以切换 Ref A 和 Ref B、显示或隐藏模板。选择 Dual Ref 时，先按 Save First，然后改变源或信号，再按 Save Second。软件将两份记录的容差包络合并，保存在选定槽位。固件包含 `N_FUNCTION_LIMIT_TEST_TEMPLATE_SETUP_DUAL_REF_SAVE_FIRST_SOURCE` 和 `SAVE_SECOND_SOURCE` 两个节点。双参考子页的具体键序没有真机截图佐证。

返回 Limit Test 后，选 Source 与 Compare To，按 Run/Stop Test 开始测试。逐点比较当前波形和模板，任意点越界即把本次记录计为失败。翻至第二页后可在 Stop After 选择手动停止，或按波形数、失败数、仿真秒数停止。模板按屏幕横坐标对齐，采样间隔不同时线性插值。H、V 容差以 0.05 格调节，计数和时间上限为 100 万，均属模拟器取值。

### Counter 与 TrendPlot

Counter 前两键控制通道显示，第三和第四键分别选择两路触发电平。根据记录在设定电平的上升交点计数，按首末交点的时间差求频率。六位有效数字为显示精度。不足两个上升交点时，改用同电平的下降交点。两种方向各自都不到两个交点时显示 `--`。停采后沿用冻结记录，不具备独立硬件计数器、真机门控时钟或精度保证。

TrendPlot 可分别指定 Source1、Type1、Source2 和 Type2。选择单路或两路组合后，类型列表按固件 `N_FUNCTION_TRENDPLOT_TYPE1`、`TYPE2` 的单通道和双通道分组切换。选择 None 隐藏该图。按第一键 Run 后开始累积，Stop 冻结趋势图。开启新一轮时清空旧值。图上保留每路最近 640 个有效点，统计值覆盖本次运行内的全部有效记录。时间横轴按有效记录的先后排列。算法复用[测量实现](TBS1052B-analysis.md)。

### 数据记录及边界

Data Logging 支持选择 CH1、CH2 或 Math。时长按第 50 页及固件菜单节点设定，0.5 至 8 小时每档半小时，9 至 24 小时每档一小时，另有 Infinite。固件旧帮助只描述前 16 档。先点击机身前面的 USB 槽插入虚拟 U 盘，选择目录并打开 Data Logging。新仿真时刻出现 Triggered 时保存波形，Single 完成时仅保存一次。底栏显示成功记录数，文件列表显示仿真时间戳。达到时长、拔盘或存满时停止。Limit Test 的 Action on Violation 可分别开启 Save Waveform 和 Save Image，图像可选 BMP 或 JPEG。

### 前面板 USB 和 Save/Recall

依据手册第 62–67、96–100、110–111 页及固件菜单节点 `N_UTILITY_FILE_UTILITIES_*`、`N_RENAME_BACK` 和 `N_FUNCTION_LIMIT_TEST_ACTION_ON_*`。软件提供一块当前面板独享的内存盘，容量为 16 MiB，目录及文件共用 512 项上限。拔出再插入保留内容，当前目录回到 `/usb0/`。关闭再打开同一面板保留数据，删除仪器或重置工程会释放数据。它不读写主机文件，不提供固件更新、物理 USB 接入或打印。

- 在 Utility 的 File Utilities 中转动多功能旋钮选择项目，按 Change Folder 进入目录。选 ↑ Up 再按 Change Folder 可返回上级。New Folder 创建 NEW_FOL，Rename 中可逐字输入、前移、后移、删除或清空。文件名采用 8.3 大写形式。Delete 需要再次确认，非空目录不能删除。More 中的 Format 仅在确认后清空虚拟盘。
- Save/Recall 支持保存设置、波形、图像和全部数据。Save All 建立 ALLnnnn 目录，内含显示通道、数学及可见参考波形的 CSV、设置和图像。设置保存当前模型属性，未覆盖所有界面临时状态。图像在 LCD 绘制后读取渲染像素，缩放至 800 × 480 后编码为 BMP 或 JPEG，受窗口缩放和可见区域影响。屏幕超出渲染区域时可能无法捕获。
- 单独保存的波形和设置分别命名为 TEKnnnn.CSV 和 TEKnnnn.SET。Recall Setup 或 Recall Waveform 选择 File 后，用 Select File 高亮文件、返回并按 Recall。波形读入 Ref A 或 Ref B，保留保存时的量程、位置和时长。CSV 存储相对于触发点的时间和幅值，沿用当前仿真记录点数，未强制重采样至真机的 2500 点。设置、时间戳和标度元数据随虚拟文件保存在内存中，未实现泰克私有二进制格式。

数据记录、限值测试和趋势图依赖面板收到的仿真帧。连续采集可能重复同一触发记录或漏过中间触发。停止采集时不增加限值和趋势计数。限值测试只接受横坐标严格递增的记录，峰值对和扫描回绕无法作为该类输入。计数、曲线、模板均为当前面板内的临时状态。
