# ProtoVirtuo 的 Agent 能力发现与行动方案

目标是让模型在需要做决定时看见合适的工具。以“LED1 是否每秒闪两次”为例，模型应知道如何测量频率、读懂测量结果，并在证据不足时说明原因。一次亮度读数无法证明闪烁频率。

## 实施与验收

| 时机 | 实施方式 | 验收 |
| --- | --- | --- |
| 客户端连接 | `initialize.instructions` 说明目标工程和常用工具分工。内置助手共用同一段指引 | 分别核对 live、等待附着和 standalone 状态 |
| 搜索与选工具 | 入口工具的描述指向关联工具。保留原工具名和参数入口 | 仅通过 `tools/list` 也能从 `simulate` 找到 `measure` |
| 调用之后 | 依据实际结果选一条短提示，单独放入后续文本块 | 同一提示去重，工程替换后可重新出现。关闭提示时仍保留 JSON、错误和图片 |
| 用户选择完整工作流 | 将 [8 个 Skill](../skills/) 编译进 MCP，支持 `prompts/list` 和 `prompts/get` | 模板正文与源码相符，示例参数通过工具 Schema 检查 |
| 失败与恢复 | GUI 透传领域错误字段，模型可根据稳定错误码找回工程或引脚信息 | 真实窗口与独立进程的读写错误一致，失败不改工程，成功编辑可撤销 |
| 工程结果核验 | 在器件引脚对应且没有命名冲突时，为物理网络电压补充逻辑符号别名 | P01 原断言、符号冲突及物理断开三种情况同时验证 |

## 提示选择

- 打开工程时，已有规格优先提示 `check_specs`。有程序或输出设置时先提示仿真和时序测量。PCB 板存在且有待布线项时再提示检查布线和 DRC。
- 面包板操作前先用 `analyze_placement`。预览出现未就位或短接时先检查触点。可应用时才提示如何转换为 `place_on_breadboard` 参数。
- 仿真出现警告或损坏时优先复核接线。时序任务使用 `measure`，确认波形、周期数、频率及占空比。一次观测未覆盖完整周期时可延长窗口。
- 导入计划需检查 `ready`。装配捕获要先确认是否返回了 `bundle_content`，插入预览还要检查 `ok`。预览中的 ID 不能当作已提交对象使用。
- 工具提示来自固定文案。服务端根据调用和返回数据推断当前阶段，通常看不到外部客户端的用户原话。客户端决定哪些信息会进入模型上下文。

## 使用与兼容

外部客户端按 [MCP 接入指南](MCP.md) 配置。支持 MCP Prompts 的客户端可选择工作流并填写可选的 `task`。下面的请求会取得仿真工作流。

```json
{"jsonrpc":"2.0","id":1,"method":"prompts/get","params":{"name":"circuit-simulation","arguments":{"task":"测量 LED1 的频率和占空比，不修改工程。"}}}
```

| 任务 | 模板 |
| --- | --- |
| 工程识别、打开和保存 | [protovirtuo](../skills/protovirtuo/SKILL.md) |
| 元件选择、接线和程序 | [circuit-design](../skills/circuit-design/SKILL.md) |
| 插孔、母线和短接 | [breadboard-layout](../skills/breadboard-layout/SKILL.md) |
| 仿真和时序 | [circuit-simulation](../skills/circuit-simulation/SKILL.md) |
| 故障诊断 | [circuit-debugging](../skills/circuit-debugging/SKILL.md) |
| 布线、DRC 和导出 | [pcb-workflow](../skills/pcb-workflow/SKILL.md) |
| 资源库、模板和目录包 | [component-library](../skills/component-library/SKILL.md) |
| 子电路捕获、插入和撤销 | [assembly-bundle](../skills/assembly-bundle/SKILL.md) |

模型能否主动调用 MCP Prompts 取决于宿主。工具调用提示不依赖宿主支持 Prompts。只读 `structuredContent` 的客户端会错过额外提示，可在传给模型时同时保留后续文本块。需要整段文本都能解析成单个 JSON 的客户端可设置服务进程环境变量 `PV_MCP_HINTS=0`。该开关只关闭新增文本块。

| 内置客户端 | 工作流提示交付 |
| --- | --- |
| Claude Code | 独立的 `--append-system-prompt` 参数 |
| Codex CLI、Gemini CLI | 工作流说明与用户原话组合成同一输入，分段标示 |
| 自定义命令 | `{prompt}` 保留原始请求，`{mcp_config}` 指向配置文件。需要工作流说明时可额外使用 `{system_prompt}` |

## 上下文预算与优化方案

先减少每次调用都会重复的文本，再按任务选择回读范围，最后让客户端按需精简工具目录。保留所有工具名、参数约束、操作标记和按结果触发的下一步建议。

1. 默认返回紧凑的 JSON 文本。宿主可以选用首个文本块或 `structuredContent`，避免把同一结果传给模型两次。后续的建议和图片仍应保留。
2. 只要确认目标和元件身份时，用 `get_design {"summary":true}`。它返回工程标识、元件 ID、标签、类型以及导线和规格数量，跳过连接图与路由计算。需要属性、代码或布线时直接用 `get_design {}`，省掉先读摘要的往返。
3. 默认保留输出契约。若客户端无需输出 Schema，在 MCP 服务进程设置 `PV_MCP_CATALOG=inputs` 并重启，仅从 `tools/list` 省略 `outputSchema`。若宿主本来就过滤这个字段，模型端不会因此节省 token。

在提交 `b6f1524` 的 47 个工具上对照优化前后的独立构建。下表采用 `o200k_base`，与下节含同期扩展的工作区记录分开统计。

| 测量对象 | 优化前 | 优化后默认 | 按需精简 |
| --- | ---: | ---: | ---: |
| 工具目录 | 20,709 | 20,681 | 9,934 |
| 独立会话初始化指引 | 164 | 111 | 同默认 |
| Blink 四步返回文本 | 3,603 | 2,369 | 同默认 |
| 其中一次完整工程回读 | 1,633 | 1,056 | 摘要 194 |

[预算测试](../tests/mcp_contract/token_budget.py) 使用同一个 Arduino Blink 文件，依次调用 `open_design`、`get_design`、`simulate` 和 `measure`。目录按紧凑 JSON 计数，调用结果逐个文本块计数，含建议。摘要单独测量。工程路径会影响计数。实际计费还取决于宿主的工具选择、缓存和消息封装。

CI 使用 UTF-8 字节数，要求精简目录小于默认目录的 65%，Blink 摘要小于完整回读的 50%，并核对目录差异和执行结果。以下第二条命令需另备 `tiktoken`、本地词表缓存和相同工具集合的旧二进制。

```bash
python3 -B tests/mcp_contract/token_budget.py ./build/ProtoVirtuo
python3 -B tests/mcp_contract/token_budget.py ./build/ProtoVirtuo --tokens --baseline ./before/ProtoVirtuo
```

## 首轮工作区验收记录

在 WSL2 Ubuntu 24.04 上使用同一工作区构建的原生程序进行验收。工具集合包含同期增加的接线、规格和台式仪器功能。

| 检查 | 结果 |
| --- | --- |
| [协议契约](../tests/mcp_contract/contract.py) | 53 个工具的名称、顺序、输入与输出契约检查通过 |
| [能力发现](../tests/mcp_contract/discovery.py) | 8 个模板正文、31 个示例和 29 步调用通过。默认追加 19 条提示，共 2,340 个字符。关闭后没有追加提示 |
| [真实窗口](../tests/mcp_contract/live_parity.py) | Xvfb 下验证目标、编辑、PNG、读写错误一致性、重复提示抑制和 Ctrl+Z 后重新附着 |
| [资源与事务](../tests/mcp_resource_cases/cases.py) | 8 组通过，包含导入冲突、两类 bundle、装配预览与撤销 |
| [固定回放](../benchmarks/protovirtuo/run.sh) | 两轮一致，7 项通过、0 项失败、2 项未知。D01 和 D02 需要独立模型评测 |
| 时序测量试用 | 只提供 Blink 工程和测量问题，Agent 选择 `measure`。仿真窗口 10 秒，观察到 4 个完整周期，频率 0.5 Hz，占空比 50%。未改写输入文件 |
| 面包板预览试用 | 另一位独立 Agent 通过 `prompts/list` 选择 `breadboard-layout`，用 `analyze_placement` 预览两种插法并用 `bench_status` 确认触点。预览前后的工程回读一致 |

## 后续评测

每次修改工具或提示时运行 [协议与发现测试](../tests/mcp_contract/README.md)。另用独立 Agent 试用未提示工具名的任务，例如核对 LED 频率、检查未接通的按钮、评估资源冲突。记录首个有效工具调用、是否有实测证据、错误恢复次数及额外文本长度。对照组设 `PV_MCP_HINTS=0`，使用相同模型、工程和任务。固定调用回放只能证明工具行为，单次模型试用也无法估计跨客户端的成功率提升。
