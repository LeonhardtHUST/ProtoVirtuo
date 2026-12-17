## Windows 启动修复

本次重发修复了 Windows 版启动时找不到内置面包板清单的问题。如果双击之前下载的 1.1.0 没有反应，或在命令行看到 `EMBEDDED_TEMPLATE_SET`，请重新下载下方的 Windows x64 压缩包，解压后运行 `ProtoVirtuo.exe`。无需删除工程、设置或个人元件库。

## 在两个工程之间传输电信号

在元件库里搜索 VEP，把虚电端子接到电路上。打开「工具 ▸ 虚电连接」查看电压、电流和仿真时间。例子中，内阻 50 Ω 的 5 V 电源接到另一工程的 50 Ω 电阻上，信号传播 10 μs 后，负载电压为 2.5 V。

- 桌面版内置 MCP 工具 `vep`。用它可以逐步驱动电路，也可以暂停、恢复或断开连接。
- [Python SDK 与示例](https://github.com/LeonhardtHUST/ProtoVirtuo/tree/v1.1.0/sdk/vep) 随源码提供，需 Python 3.10 或更高版本。网关支持 Unix 套接字、回环 TCP 和 HTTP(S) 流。[VEP/1 手册](https://github.com/LeonhardtHUST/ProtoVirtuo/blob/v1.1.0/docs/VIRTUAL_ELECTRICAL_PROTOCOL.md) 介绍了接线、协议字段、延迟、录制和回放。
- 虚电二端口使用共参考端的无源导纳模型。虚电线至少延迟一个仿真步。仿真时间与现实时间可以不同。

## 接线与测量

- 新工程默认使用 SYB-500 面包板。从虚电引脚、仪器或探针引出的第一根线默认画成自由曲线。已有接线的引脚沿用当前视图中最近的线型。
- 打开「文件 ▸ 示例 ▸ SDS824X HD」比较四路波形。示波器支持百万点采集、串行触发及 UART、I²C、SPI、CAN 和 LIN 解码。另有双通道示波器、信号发生器和直流电源可供搭建实验台。
- 可在工具菜单中编辑仿真规格，检查元件容差对结果的影响。通过 MCP 批量接线后，可以一次撤销整批改动。

## 下载与兼容性

下方提供 macOS、Windows x64 和 Linux x86_64 桌面包，均未签名。[网页编辑器](https://leonhardthust.github.io/ProtoVirtuo/app/) 可直接试用。外部虚电连接需要桌面版。

仍可打开旧版 `.dez` 文件。建议使用 1.1.0 或更新版本打开含虚电元件的工程。保存时只保留元件和接线，重新打开后需再次连接。虚电元件不占 PCB 焊盘，也不列入物料清单。

ProtoVirtuo 整体采用 GPL-3.0-only。原项目的 MIT 声明和第三方许可见安装包内的 LICENSE、CREDITS.md 和 THIRD_PARTY_NOTICES.md。
