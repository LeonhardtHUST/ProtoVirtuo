## 通过 MCP 操作仪器

- 用 `bench_status` 查看实验台摘要，或按设备和字段查询参数、单位与取值范围。两款示波器、信号发生器、直流电源、万用表和探针共覆盖 172 个配置项。
- 用 `read_scope` 单独读取一路波形或分析结果。在 SDS824X HD 示例中，读取 64 个 FFT 频点时省略原始波形，响应从 2,764 降至 721 token。SDS824X HD 还支持任意两路输入的加、减、乘运算。
- 新增或修改仪器时，参数名、单位、取值和串行触发通道会经过校验。如果写入失败，整组修改都不会生效。旧脚本若依赖未定义的属性或越界值，请根据错误返回的字段路径修正。

详见[调用示例和测试方法](https://github.com/LeonhardtHUST/ProtoVirtuo/blob/v1.3.0/docs/MCP_INSTRUMENT_AUDIT.md)。

## TBS1052B 旋钮快捷操作

按下垂直 Position 将当前通道的位置归零，按下垂直 Scale 切换粗调和细调，按下水平 Scale 开关 Zoom。后两项保留当前量程和主时基。这三项是 ProtoVirtuo 为模拟面板增加的快捷操作。Zoom 仅影响仪器窗口。

## 下载与兼容性

下方提供 macOS、Windows x64 和 Linux x86_64 桌面包，均未签名。也可使用[网页编辑器](https://leonhardthust.github.io/ProtoVirtuo/app/)。工程格式和 VEP/1 协议保持不变，仍可打开旧版 .dez 文件。

ProtoVirtuo 采用 GPL-3.0-only。原项目的 MIT 声明和第三方许可见安装包内的 LICENSE、CREDITS.md 和 THIRD_PARTY_NOTICES.md。
