# 真实社区 Fritzing 零件抽样

来源：[fritzing/fritzing-parts](https://github.com/fritzing/fritzing-parts)（CC BY-SA 3.0，仅用于验证，不入库）。脚本：`fetch_and_report.py`（联网，不在 ctest 中）。

结果：**8/8 PASS**（`--import-fritzing` 作为新零件）

| 零件 | 源路径 | 结果 | 错误/说明 | 解析 warning | 产物 |
|---|---|---|---|---|---|
| SMD resistor 0805 (core) | `core/SMD_resistor_0805.fzp` | PASS | — | — | 14 KiB, 2 pins, 20 prims (4 mesh), version 5 |
| 555 timer DIP-8 (core) | `core/555timer.fzp` | PASS | — | — | 15 KiB, 8 pins, 53 prims (10 mesh), version 5 |
| 1602 character LCD (core) | `core/lcd-GDM1602K.fzp` | PASS | — | — | 143 KiB, 16 pins, 105 prims (15 mesh), version 5 |
| Arduino Nano board (core) | `core/Arduino Nano3(fix).fzp` | PASS | — | — | 290 KiB, 36 pins, 476 prims (128 mesh), version 5 |
| AM2302 sensor module (contrib) | `contrib/AM2302_Humidity_and_Temperature_Sensor__cafbd7d627e73316b9803d750df13435_50.fzp` | PASS | — | — | 100 KiB, 3 pins, 39 prims (3 mesh), version 5 |
| Grove OLED 128x96 (core) | `core/seeed_grove_oled_128x96.fzp` | PASS | — | — | 52 KiB, 4 pins, 69 prims (9 mesh), version 5 |
| TE relay (core) | `core/TE_RELAY.fzp` | PASS | — | — | 159 KiB, 4 pins, 36 prims (9 mesh), version 5 |
| Potentiometer with switch (core) | `core/potentiometer_dial_switch_5.fzp` | PASS | — | — | 9 KiB, 5 pins, 49 prims (9 mesh), version 5 |

## 说明

- fixture 不提交：fritzing-parts 为 CC BY-SA，测试通过脚本按需拉取；需要离线复现时在本地保留临时 `.fzpz`。
- 失败/警告按上面的「错误/说明」「解析 warning」两列记录，后续修解析器时以此为准。
