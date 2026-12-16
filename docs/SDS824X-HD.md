# SIGLENT SDS824X HD 面板

[原生面板](../src/bench_sds.inc)使用本机的四路仿真记录。打开 SDS824X HD 示例，启动仿真并打开仪器，在同一浮窗里可操作前面板和触屏。

![SDS824X HD 示例运行时的四路波形和前面板](assets/img/scope.webp)

## 依据

| 资料 | 用途 |
| --- | --- |
| [SDS800X HD User Manual EN01A](https://siglentna.com/wp-content/uploads/dlm_uploads/2024/02/SDS800X_HD_UserManual_EN01A.pdf) 封面及第 21、31、36–40、46 页 | 正面机壳、屏幕位置、按键铭文和组别、六个旋钮、CH1–4 端子及颜色 |
| 同一手册第 26–35、41–48、219–220 页 | 触屏、菜单栏、参数框、面板键和触屏入口的对应关系、Save 和 Quick Action |
| 用户提供的《SDS800X HD 数据手册》CN01D 封面、型号对照和规格表 | 核对四通道机型、前面板、7 英寸 1024 × 600 屏幕、10 × 8 格、带宽和量程 |
| 用户提供的《SDS800X EDU 快速指南》CN01A 第 9–22 页 | 交叉核对中英文术语与共用手势。EDU 是另一产品线，通道数、量程和选件按 HD 资料处理。水平旋钮采用 HD 手册第 38 页的按压逻辑，可直接进入 Zoom |

以 HD 手册封面 1172 × 781 图的左上角为原点。正视图机壳和脚架范围约为 (113, 196) 至 (1050, 682)，屏幕约为 (161, 247) 至 (637, 510)。绘制时把屏幕逻辑坐标映射到该区域。面板文字、图标、塑料件与金属件为原生图元近似，未将照片铺到控件上。使用英文界面。显示的 200 MHz、2 GSa/s 和 12-bit 是面板铭牌规格，实际仿真记录取决于求解器。

## 常用操作

- **通道**。按 1–4 键开启或激活通道，再按当前激活键关闭。点击底部通道框可快捷调整量程、偏移和粗细档。按加号可恢复已关闭的通道。通道侧栏提供耦合、20 MHz 限带、探头比例、反相和隐藏。隐藏后仍参与采集。
- **旋钮**。在旋钮上滚动或按住上下拖动。点按垂直量程旋钮切换粗细档，点按两个 Position 旋钮分别归零，点按 Level 取触发源的记录中点。触屏侧栏蓝色高亮的数值由通用旋钮调节，选项列表可转动后按压确认。无高亮项且未开启光标时，通用旋钮调节波形亮度。
- **时基**。在波形区左右拖动调整延迟，上下拖动调整活动通道位置。透过底部时基框或水平旋钮调整时基。Zoom 将上方约三分之一留给主波形，下方显示放大区。点击区域或按压水平档位旋钮选择控制对象。Roll 把时基调整到至少 50 ms/div。Touch 键可开关触屏。
- **触发与采集**。Setup 键、顶部 Trigger 菜单或底部触发参数框均可打开触发设置。支持下表所列触发方式、四路触发源、斜率、电平、耦合、释抑，以及 Auto、Normal 和 Single。Run/Stop 控制采集。Auto Setup 根据可见记录调整垂直档位，并在有可用频率读数时选择触发源和时基。
- **分析**。Cursors 提供两条时间和两条电压光标，可拖动或通过通用旋钮调整。Measure 显示频率、峰峰值、均值、有效值、上升和下降时间。Math 提供两路加、减、乘和单源 FFT。Ref 可冻结当前记录作对照。Navigate 在合计约 100 万个时间点、最多 64 条面板记录之间前进、后退或暂停。
- **显示和存储**。Display 可调网格、亮度、余辉和菜单样式。Save 默认将当前 LCD 捕获为 BMP，Utility 可切换为保存配置或记录。设置和波形各有一个临时槽，截图使用面板内存，容量为 16 MiB。Quick Action 首次按下打开设置，可绑定触发源轮换、斜率切换、余辉或测量。

## 采集与 MCP

四个输入共用 gnd。每路使用 1 MΩ 与 17 pF 并联负载，AC 耦合以 2 Hz 高通近似，带宽在 200 MHz 和 20 MHz 之间选择。以八格电压跨度除以 4096 估算 12 位量化步长。模型未复现输入过载或真实 ADC 码型误差。Roll 在 50 ms/div 及更慢时可用。

通过 `load_example` 加载 `SDS824X HD`，对 `OSC1` 使用 `control_scope` 的 `run`，再调用 `read_scope`。示例的 C1 为 1 kHz 正弦，C2 为 2 kHz 方波，C3 为 2 V 电源，C4 接两只 1 kΩ 电阻的中点。可以将 `trigger` 设为 CH1 至 CH4，使用 `scaleN`、`coupleN`、`bwN`、`invertN`、`positionN`、`fineN` 和 `showN` 控制第 N 路。MCP 支持用 `source` 选择分析通道，也可直接指定 `CH3-CH4` 等成对运算。四路波形共享同一组横坐标。

## Trigger 与 Acquire

按 Setup 进入 Trigger。以下行为按[英文用户手册第 15.5 节](https://siglentna.com/wp-content/uploads/dlm_uploads/2024/02/SDS800X_HD_UserManual_EN01A.pdf#page=83)实现。过阈时刻用相邻求解点插值，触发判定在显示抽样之前完成。双阈值模式下按 Level 切换阈值，旋转调节，也可以直接拖动屏幕右侧的两个标记。

| triggerType | 触发事件 | 可调属性 |
| --- | --- | --- |
| Edge | 指定方向的电平交越 | level、slope |
| Pulse | 脉冲结束，宽度符合比较条件 | pulseWidth、pulseWhen |
| Slope | 同方向依次越过两个阈值，所用时间符合条件 | lowerLevel、upperLevel、timeLimit、pulseWidth、upperTime |
| Window | 从上边界向上或下边界向下穿出窗口 | lowerLevel、upperLevel |
| Interval | 相邻同向边沿的间隔符合条件 | timeLimit、pulseWidth、upperTime |
| Dropout | Edge 等待下一同向边沿，State 等待反向边沿，超时触发 | dropout、pulseWidth |
| Runt | 脉冲穿过第一阈值又返回，未到第二阈值 | lowerLevel、upperLevel、slope |
| Nth Edge | 空闲时间达标后的第 N 个指定方向边沿 | pulseWidth、edgeNumber、slope |

时间比较支持小于等于、大于等于、范围内和范围外。范围下限使用 pulseWidth，上限使用 upperTime。窗口采用绝对阈值。部分时间范围复用仿真器的 33 ns 至 10 s 范围和脉宽容差，未复现全部硬件档位。

在 Acquire → Memory Depth 或通过 MCP 的 memoryDepth 选择 10k、100k 或 1M。档位名参照[鼎阳编程指南的 ACQuire:MDEPth 表](https://siglentna.com/wp-content/uploads/dlm_uploads/2024/09/SDS2000X-HD_ProgrammingGuide_EN11G.pdf#page=41)。本实现按四路同时采集建模，求解时间步受输入信号、时基和计算预算限制。切换深度会清空正在采集的记录。大记录在独立 MCP 中可用 control_scope 的 step 继续采集，用 read_scope 的 offset 和 limit 分页读取。采集中点数可能小于目标值。画面按像素保留局部峰谷，MCP 读取和解码使用绘图前的记录。1M 表示每通道最多一百万个时间点。面板绘制直接读取仿真记录。为限制内存，单台仪器的历史记录最多保留 64 帧且累计不超过一百万个时间点，超过 100k 的记录最多每 100 毫秒保存一帧。1M 满记录只容纳一帧历史。

## 串行触发

在 Setup → Type → Serial 选择协议。[HD 手册第 16 章](https://siglentna.com/wp-content/uploads/dlm_uploads/2024/02/SDS800X_HD_UserManual_EN01A.pdf#page=98) 说明了信号分配、阈值、触发条件和 Protocol Copy。仿真使用 `trigger` 和 `level` 设置第一路及判决阈值，`serialProtocol` 选择协议，`serialCondition` 选择事件。更换协议时重置为有效的首个触发条件。通过通用旋钮调整蓝色高亮值。

| 协议 | 支持的触发条件 | 输入及限制 |
| --- | --- | --- |
| UART | Start、Stop、Data、Error | RX，8N1，高电平空闲，最低位在前 |
| I²C | Start、Stop、Restart、No Ack、Address、Data | SCL 和 SDA，匹配 7 位地址或首个数据字节 |
| SPI | Data | CLK、一路数据、CS，按所选边沿采样，8 位 MSB 在前。片选与数据共用第二阈值 |
| CAN | Start、ID、Remote、ID + Data、Error | CAN_H 单路。Curr ID Byte 选择从低位起的调节字节，ID 最高为 29 位 |
| LIN | ID、ID + Data、Error | LIN 单路，6 位 ID。未提供独立 Break 条件 |

`serialSecond`、`serialLevel2` 指定 SDA 或 SPI 数据线及阈值。SPI 使用 `serialCS`、`serialPolarity`、`slope`。UART、CAN、LIN 通过 `serialBaud` 设速率。`serialId` 和 `serialValue` 使用十进制整数，面板显示十六进制，数据匹配限首字节，SPI 按完整 8 位字比较。仿真对需要校验的帧在收齐足够数据后判定，触发位置可能晚于帧首。

在 Decode 或 Serial 菜单中按 Protocol Copy，可双向复制当前总线与串行触发共用的设置。复制到触发时启用 Serial 并重置条件。UART 仅接受上述格式，SPI 需要显式片选及 8 位 MSB，优先使用 MOSI，关闭 MOSI 时用 MISO。CAN 只复制 CAN_H。复制回解码时不推断未指定的额外信号，SPI 数据映射为 MOSI。总线显示开关独立控制。

## 串行解码

依据 [HD 手册 EN01A 第 90–106 页](https://siglentna.com/wp-content/uploads/dlm_uploads/2024/02/SDS800X_HD_UserManual_EN01A.pdf#page=100)。按面板 Decode 键或点击 Analysis → Decode，在 Bus 中选择 Bus1 或 Bus2。Bus Operation 分别控制两条总线。Bus Display 设置纵向位置以及 Binary、Decimal、Hex 或 ASCII 显示方式。Result List 展示当前所选总线的解码帧，时间为帧起点相对于触发点的偏移。滚轮可翻阅结果。选 Protocol Signals 调通道和电压阈值，选 Protocol Config 配置协议，向下滚动侧栏可查看下方项目。

- **UART**。RX、TX 可分别接不同的模拟通道，TX 可关闭。默认 9600 bit/s、8 个数据位、无校验、1 个停止位、高电平空闲、最低位先发。支持 600 至 115200 bit/s 的九个预设及自定义速率、5 至 8 个数据位、无校验、奇偶校验、固定 Mark 或 Space、1、1.5 或 2 个停止位及位序选择。算法按起始沿对齐并在位中心读数。校验或停止位不符时结果表标记 Parity 或 Framing。
- **I²C**。SCL 和 SDA 分配给不同通道。在 SCL 高电平期间识别起始、重复起始和停止，在上升沿采集数据。支持 7 位地址和 10 位寻址的写入及重复起始读取。每个地址或数据字节后的 A、N 分别表示 ACK 和 NACK。写地址为绿色，读地址为黄色。开启 Include R/W Bit 后，7 位地址 0x4E 的写、读显示为 0x9C、0x9D。

- **SPI**。分配 CLK、MOSI、MISO 和 CS，可单独关闭数据线。选择上升或下降沿以及低有效、高有效或 Clock Timeout 分帧。两个方向同时开启时按行显示。Protocol Config 设置 4–32 位和 MSB 或 LSB 在前。
- **CAN**。选择 CAN_H 和可选 CAN_L。波特率有 5、10、20、50、100、125、250、500、800 kb/s、1 Mb/s 或自定义。结果显示 ID、数据帧 D 或远程帧 R、长度、数据、CRC 和应答。不含 CAN FD。
- **LIN**。选择一路模拟信号。提供 600、1200、2400、4800、9600、19200 bit/s 或自定义。结果显示 ID、长度、数据、ID 奇偶校验与校验和。

MCP 调用 `read_scope` 时将 `analysis` 设为 `UART`、`I2C`、`SPI`、`CAN` 或 `LIN`，用 `source` 和 `second` 指定 RX/TX、SCL/SDA、CLK/MOSI 或 CAN_H/CAN_L，LIN 只用 `source`。SPI 可另设 `miso` 和 `cs`。按通道顺序使用 `threshold` 至 `threshold4` 设置判决电平。返回的 `analysis.frames` 包含时间和错误。SPI 用 `words` 返回无符号数据字，其他协议用 `data` 返回字节。CAN 和 LIN 的 `address` 表示帧 ID。

[解码器](../src/sds_decode.h)只使用当前记录的样点和时间轴，不读取信号发生器的配置或发送内容。每个 UART 位的采样间距需不超过约半个位宽，建议至少每位 8 点。可调整水平延迟，让窗口从起始沿前的空闲区开始。窗口若从帧的中间开始，某个数据位跳变可能被误判为起始沿。I²C 需要分辨时钟和数据的独立跳变。稀疏采样、噪声、截断帧均可能导致漏报或误判。峰值包络、扫描回绕等横坐标非严格递增的记录不参与解码。总线标签按完整记录定位，结果表只列所选总线。屏幕宽度不足时总线红点表示隐藏了部分内容，可通过结果表或 MCP 查看。

## 固件核查

[固件包核查](SIGLENT-firmware.md)记录了共同字节区间及复核步骤。用户提供的 1.1.6.5 英文固件包 SHA-256 为 `37c11aff5d78af1bb74685da976c79d135d9fb704f2e5911690c9cb7a311c649`。解压所得 ADS 为 `408c98a309436a2b93da5b1bf7f0200a24eb8503cb323c4f94a0f8d014e9c972`。静态分析未识别可直接使用的菜单字符串或图标，无法据此还原完整状态机。随包版本记录提到 1.1.6.2 的 XY 分屏和 1.1.6.5 的进度条阈值修订，不能用这些文字推断全部交互细节。

## 仿真边界

底部采样点数和速率根据当前显示记录估算。受求解器步进、采集模式和显示窗口影响，不能据此推断硬件采样率或存储深度。历史记录及余辉取自面板刷新帧。FFT 和测量复用项目分析代码，非均匀或回绕记录会限制可用的读数。探头倍率只影响部分显示换算，未模拟探头自身响应。

触屏保留常用路径，使用鼠标滚轮替代双指缩放。参数选择、快捷菜单和部分列表简化，未复刻完整数字键盘、全部数学运算、触发种类、测量统计、分段采集或外部数字探头。Digital 会提示未连接数字探头。前置 BNC 接线使用工作台元件端点。前面板电源控制本机采集和显示，不执行固件开机程序。关闭再打开面板会保留参考、历史和截图，删除仪器或重置工程会清空这些临时数据，截图没有主机文件导出或相册回放。未模拟真机文件系统、通信端口或选件授权。
