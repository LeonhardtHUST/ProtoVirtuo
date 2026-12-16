# VEP/1 虚电网关与 Python SDK

把一个工程里的 5 V 电源接到另一个工程里的 50 Ω 电阻上。下面的实验用一根单程延迟 10 μs 的虚电线连接两个进程，随后在新会话里回放同一段波形。

需要 Python 3.10 或更高版本和支持 `vep` 的 ProtoVirtuo 桌面可执行文件。SDK 只用 Python 标准库，随仓库采用 GPL-3.0-only。网关通过 MCP 标准输入输出驱动求解器，客户端只能调用虚电操作。电路模型、字段和时序见 [VEP/1 协议手册](../../docs/VIRTUAL_ELECTRICAL_PROTOCOL.md)。

## 试接两个工程

在仓库根目录打开 Bash，按顺序执行下面的命令。若使用发布包，把 `PV_BIN` 改成解压后的可执行文件路径。示例用私有临时目录保存工程、监听地址和录制文件。令牌保存在当前 shell 的环境中，避免打印它们或把它们写进命令行。

```bash
export PYTHONPATH="$PWD/sdk"
PV_BIN="$PWD/build/ProtoVirtuo"
demo=$(mktemp -d)
export VEP_TOKEN="$(python3 -c 'import secrets; print(secrets.token_hex(32))')"
export VEP_READ_TOKEN="$(python3 -c 'import secrets; print(secrets.token_hex(32))')"
python3 -m vep.projects --binary "$PV_BIN" "$demo/circuits"
```

[工程生成器](projects.py) 会新建目录，列出五个文件和各自的端口 ID。示例中每个工程的第一个元件都是虚电元件，ID 为 1。自建工程请以 `list` 返回的 `ports` 和 `peer_ports` 为准。

| 工程 | 接线 | 用途 |
| --- | --- | --- |
| `source.pvt` | 5 V 电池的正极经 48.5 Ω 接 +，负极接 −。电池内阻为 1.5 Ω | 50 Ω 源端或开路电压测量 |
| `load.pvt` | 50 Ω 跨接 +、− | 匹配负载或外部电压源实验 |
| `open.pvt` | 1 GΩ 跨接 +、− | 近似开路，保留明确的回线 |
| `short.pvt` | +、− 直接相连 | 短路反射 |
| `twoport.pvt` | 同一电源支路接 1+，50 Ω 负载接 2+，两路共用 COM | 改变二端口导纳 |

为方便重复实验，下面两个函数负责启动和关闭网关。`--tcp 0` 和 `--http 0` 让操作系统分配空闲端口。网关就绪后向标准输出写一行 JSON，按 Unix、TCP、HTTP(S) 的顺序列出已启用的地址。这里取第一个地址。

```bash
start_vep_demo() {
    local endpoints
    endpoints=$(mktemp "$demo/urls.XXXXXX") || return 1
    python3 -m vep.gateway --binary "$PV_BIN" --tcp 0 --http 0 "$@" >"$endpoints" &
    gateway_pid=$!
    for ((n=0; n<500; n++)); do
        if grep -q ']' "$endpoints"; then
            VEP_ADDRESS=$(python3 -c 'import json,sys; print(json.load(sys.stdin)[0])' <"$endpoints") || return 1
            export VEP_ADDRESS
            cat "$endpoints"
            return 0
        fi
        kill -0 "$gateway_pid" 2>/dev/null || return 1
        sleep 0.1
    done
    kill -TERM "$gateway_pid"
    wait "$gateway_pid"
    return 1
}

stop_vep_demo() {
    kill -TERM "$gateway_pid"
    wait "$gateway_pid"
}

start_vep_demo --project "$demo/circuits/source.pvt" --peer "$demo/circuits/load.pvt" --record "$demo/trial.ndjson"
python3 -m vep.examples "$VEP_ADDRESS" list
python3 -m vep.examples "$VEP_ADDRESS" line --part 1 --peer-part 1
stop_vep_demo
```

输出的每一行依次是仿真时间（秒）、源端样本和负载端样本。例子每 1 μs 交换一次信号，特性阻抗为 50 Ω。负载端前 10 个样本为零，第 11 个样本应接近 2.5 V、−0.05 A。负号表示电流从虚电端子流向负载。把 `--peer` 改成 `open.pvt` 或 `short.pvt` 的路径可观察反射，记得去掉 `--record` 或换用新文件名。

### 回放

用同一版本和初始工程重启网关，不传 `--record`。成功时示例输出 `Verified ticks: 30`。

```bash
start_vep_demo --project "$demo/circuits/source.pvt" --peer "$demo/circuits/load.pvt"
python3 -m vep.examples "$VEP_ADDRESS" replay --record "$demo/trial.ndjson"
stop_vep_demo
```

录制文件包含输入与测量值，请只回放可信文件，分享前检查内容。回放会重新驱动求解器，逐批精确比较结果。有关误差、失败和录制范围，见[录制与恢复](../../docs/VIRTUAL_ELECTRICAL_PROTOCOL.md#录制与恢复)。

## 单端开发

每次只启动一个网关，选择要打开的工程。以下三次实验分别演示外部电压源、高阻观测和无源二端口。每个示例结束时都会停止会话。

```bash
start_vep_demo --project "$demo/circuits/load.pvt"
python3 -m vep.examples "$VEP_ADDRESS" source --part 1
stop_vep_demo

start_vep_demo --project "$demo/circuits/source.pvt"
python3 -m vep.examples "$VEP_ADDRESS" observe --part 1
stop_vep_demo

start_vep_demo --project "$demo/circuits/twoport.pvt"
python3 -m vep.examples "$VEP_ADDRESS" twoport --part 1
stop_vep_demo
```

`source` 依次施加 0、5、0、−5 V，负载分得一半电压。`observe` 应读到约 5 V，返回值中没有电流字段。`twoport` 先在 1+ 与 2+ 之间接入等效 50 Ω，再切换到 100 Ω。第一窗的两路电压约为 3.33 V 和 1.67 V。

### 在同一个 Python 程序中驱动和订阅

先在 Bash 里运行 `start_vep_demo --project "$demo/circuits/load.pvt"`。把下面的代码保存为 `"$demo/readback.py"`，在同一终端执行 `python3 "$demo/readback.py"`。结束后运行 `stop_vep_demo`。

```python
import asyncio
import os
from contextlib import aclosing
from vep import Client

async def main():
    address = os.environ["VEP_ADDRESS"]
    driver = Client(address, os.environ["VEP_TOKEN"])
    reader = Client(address, os.environ["VEP_READ_TOKEN"])
    part = (await driver.call("list"))["ports"][0]["part"]
    session = await driver.call("start", step_s=1e-6,
                                bindings=[dict(part=part, mode="source", resistance_ohm=50)])
    epoch = session["epoch"]
    try:
        async with aclosing(reader.samples()) as stream:
            ready = await anext(stream)
            assert ready["ready"] and ready["epoch"] == epoch
            rows = [[dict(part=part, e_V=v)] for v in (0, 5, 0)]
            reply = await driver.call("step", epoch=epoch, tick=ready["tick"], rows=rows)
            batch = await anext(stream)
            assert batch["gap"] == 0 and batch["frames"] == reply["frames"]
            for frame in batch["frames"]:
                print(frame["time_s"], frame["samples"][0])
    finally:
        await driver.call("stop", epoch=epoch)

asyncio.run(main())
```

多个客户端分开运行时，先由驱动端 `start`，再用 `python3 -m vep.examples "$VEP_ADDRESS" watch` 订阅。看到 `ready` 后再推进时间，避免错过开头。观察者可以跟踪正在运行的会话，无法补读历史。若 `gap` 大于 0，前面有若干窗未送达。需要完整记录时，在网关端启用录制。

### Python 接口

| 调用 | 返回值和限制 |
| --- | --- |
| `Client(address, token, *, cafile=None, timeout=30)` | 地址须含协议和显式端口，Unix 地址使用绝对路径。HTTPS 默认校验证书，可传私有 CA 文件 |
| `await client.call(action, **params)` | 返回解包后的 `result` 字典。参数和回复见[操作表](../../docs/VIRTUAL_ELECTRICAL_PROTOCOL.md#网关操作)。每次调用新建连接 |
| `async for item in client.samples()` | 返回就绪标记和后续批次，收到结束标记后退出。提前退出时用 `aclosing` |
| `await client.replay(path)` | 返回最后一个会话验证到的 tick，退出时尝试停止所开的会话 |

`timeout` 的单位是秒，适用于普通调用和订阅的首条响应。订阅就绪后的等待没有客户端超时，可按需用 `asyncio.wait_for` 包裹 `anext`。网关拒绝请求或回放不一致时 SDK 抛出 `ValueError`。超时、传输中断或收到不完整帧时，先查 `await driver.call("status")`，再按[恢复规则](../../docs/VIRTUAL_ELECTRICAL_PROTOCOL.md#录制与恢复)处理。

## 传输选择与权限

- 本机 Unix 域套接字用 `--unix "$demo/vep.sock"`，上级目录须存在且路径空闲。客户端地址为 `unix://` 加绝对路径。Windows 可用 `--tcp 0`。TCP 只监听 `127.0.0.1`。
- `--http 0` 默认仅在回环提供 HTTP。加 `--cert server.pem --key server.key` 启用 HTTPS。跨主机时再用 `--host` 指定可达的本机 IPv4 地址，客户端选用与证书匹配的主机名或 IP。命令行示例支持 `--cafile`。请在受信网络中使用，并关闭代理的流缓冲。
- 必须设置 `VEP_TOKEN`。可选的 `VEP_READ_TOKEN` 仅允许查状态和订阅当前会话的全部样本。两者应为不同的随机值，各至少 24 个可打印 ASCII 字符。每个网关只安排一个驱动方。可重复使用 `--allow-part ID` 和 `--allow-peer ID` 分别限制主工程、对端工程的可见和可绑定元件。默认开放所选工程的全部虚电元件。
- `--project` 在独立进程加载文件。要在桌面观察仿真，先打开工程，改用 `start_vep_demo --attach`，运行 `list` 核对端口，再在 **工具 ▸ 虚电连接** 查看读数。`--attach` 和 `--project` 互斥。`--peer` 始终独立加载。编辑工程会结束会话，切换工程后应重新核对 ID 和权限。
- 短连接关闭时会话仍保留。退出前调用 `stop`，Unix 上可用 Ctrl+C 或 SIGTERM 关闭网关。实验结束后运行 `unset VEP_TOKEN VEP_READ_TOKEN VEP_ADDRESS`，按需保留 `$demo` 下的工程和录制文件。

## 其他语言的线协议

直接按 [VEP/1 传输格式](../../docs/VIRTUAL_ELECTRICAL_PROTOCOL.md#传输格式)实现即可。Unix/TCP 用 4 字节大端长度加 JSON。HTTP(S) 用 `POST /vep/1` 操作会话，`GET /vep/1/samples` 接收 NDJSON 流。完整示例可对照 [客户端](./__init__.py)、[网关](gateway.py) 和 [会话控制](solver.py)。

运行 `python3 -B sdk/vep/test_vep.py ./build/ProtoVirtuo` 可在本机动态端口上验证工程间通信。HTTPS 测试另需 openssl，安装 ngspice 后还会对照 30 窗匹配线波形。
