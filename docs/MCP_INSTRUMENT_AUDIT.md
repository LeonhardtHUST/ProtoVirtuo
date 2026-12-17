# MCP 仪器能力与调用成本

审计以 [MCP 接口](MCP.md#instruments-and-physical-wiring)和内置仿真模型为准。Agent 应能找到设备、查出合法设置、写入并验证结果。面板动画、菜单位置和实物固件不计入属性覆盖率。

## 覆盖范围

[端到端测试](../tests/mcp_contract/bench.py)逐台放置设备，比较默认属性、`get_part_info` 的属性定义与 `bench_status` 返回的控制项，再整组写回默认值并核对回执。6 类设备的 172 个键均通过这项检查。该检查能发现漏项，无法证明每种参数组合都产生正确波形。

| 设备 | 属性数 | Agent 可执行的任务 |
| --- | ---: | --- |
| [TBS1052B](TBS1052B.md) | 27 | 设置双通道耦合、量程、粗细调、位置、显隐、触发和采集，读取测量值、光标、数学波形和 FFT |
| [SDS824X HD](SDS824X-HD.md) | 58 | 设置四通道、存储深度和触发，对任意两路做加减乘，解码 UART、I2C、SPI、CAN 和 LIN |
| [SDG1032X](SDG1032X.md) | 69 | 配置双通道、任意波形、扫频、调制、突发、显示负载和输出开关 |
| [UTP1306](UTP1306.md) | 16 | 设置电压、限流、保护、存储组和输出，用带负载的电路检查恒压与恒流状态 |
| 通用万用表 | 1 | 选择电压或电流档，读取 `simulate.meters` 或已有采集帧中的显示值 |
| 测试探针 | 1 | 选择颜色，用 `attach_probe` 放置探针，通过 `tipContacts` 和 `pinNets` 检查接触与接线 |

## 优化顺序与使用方法

1. **先找设备。** 用 `bench_status {"detail":"summary"}` 取得标签和连接。已知目标时直接传 `part`。放置前可用 `get_part_info` 查引脚和属性名。TBS 的垂直位置与显隐使用 `pos1/2`、`display1/2`，SDS 使用 `position1…4`、`show1…4`。
2. **只查需要的约束。** 例如 `bench_status {"part":"OSC1","detail":"controls","keys":["timeDiv","delay"]}` 返回单位与上下界。省略 `detail` 可读取当前值。改变时基后，水平偏移的范围也会改变。发生器的频率、幅值、偏置、占空比和边沿时间同样存在联动。
3. **成组写入。** 给 `set_part_properties` 传 `summary:true`，只回传设备标识和本次提交的属性。`add_part` 和 `set_part_properties` 按合并后的配置校验本次提交的字段。遇到未知键、错误单位、越界值、无效枚举或错误的任意波形数据，整次写入失败。按 `issues[0].pointer` 定位字段并修正。既有工程加载方式不变。
4. **用采集数据验收。** 用 `control_scope` 启动采集，先用 `read_scope` 的 `limit:0` 读取测量值。看波形时指定 `payload:"source"` 和 `source`。只要分析结果时指定 `payload:"analysis"` 和 `analysis`。跨通道减法按 `source - second` 计算。需要逐页比对时先停止采集，避免混用不同帧。

### SDS 串行触发

`serialCondition` 的选项随 `serialProtocol` 变化。切换总线时可在一次写入中指定协议、触发条件和通道。下面的示例在 CH1 上采样时钟，在 CH2 上采样数据，在 CH3 上检测片选。

```json
{
  "part": "OSC1",
  "summary": true,
  "properties": {
    "triggerType": "Serial",
    "serialProtocol": "SPI",
    "serialCondition": "Data",
    "trigger": "CH1",
    "serialSecond": "CH2",
    "serialCS": "CH3",
    "serialValue": "166"
  }
}
```

串行触发需要指定输入通道。I2C 和 SPI 的时钟与数据必须使用不同通道，SPI 的片选还需独占一路。上述限制针对采集触发。对已有记录调用 `read_scope` 做解码时，参数由该工具的输入模式定义。

## 成本实测

以提交 `468162d` 为基线，在 WSL2 上用同一个 SDS824X HD 示例采集 5 ms。用 `o200k_base` 计算 MCP 文本块，结构化副本、请求和传输封装不重复计入。每行是一次调用的响应，节省比例取整。完整响应仍为默认选项。

| 任务 | 完整响应 | 按需响应 | 节省 |
| --- | ---: | ---: | ---: |
| 查找设备与连接 | 1,155 | 141 | 88% |
| 读取 CH1，保留横轴和默认的 256 个点 | 7,463 | 4,488 | 40% |
| 只读取 FFT，limit 为 64 | 2,764 | 721 | 74% |
| 只读各通道测量值，沿用已有的 limit 为 0 | 7,463 | 305 | 96% |

工具数保持 56。完整目录从 24,945 降到 24,939 token，初始化指引从 123 增至 131。客户端允许省略输出模式时，设置 `PV_MCP_CATALOG=inputs` 可将目录降到 12,867 token。该选项会移除 `outputSchema`，依赖它的客户端应保留默认模式。

[成本回归](../tests/mcp_contract/token_budget.py)默认按字节检查，并核对精简前后的 CH1 与 FFT 数据。安装 tiktoken 并缓存词表后可运行以下命令。将 `$BASELINE` 指向基线可执行文件。

```sh
python3 -B tests/mcp_contract/token_budget.py build-wsl/ProtoVirtuo --baseline "$BASELINE" --tokens
```

## 使用边界

- TBS 垂直 Position 归零和 Scale 粗细调可分别写入 `posN` 和 `fineN`。水平 Scale 切换的 Zoom 仅影响窗口。MCP 可分页查看采集记录，无法切换该窗口的放大镜状态。
- MCP 没有提供每个面板按键、历史浏览或弹窗的远程操作。若后续需要跨会话对照参考波形，应先定义记录标识、冻结与失效规则，再开放读取接口。
- 属性回执表示已保存的配置。模式切换可能使旧设置暂时失效，仿真还会按设备分辨率取整。检查实际输出时要核对供电、通道使能、接线、负载与采集读数。独立会话编辑工程后需重新采集。
