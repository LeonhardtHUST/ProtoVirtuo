---
name: pv-verify
description: 为 ProtoVirtuo 原生代码、文件格式、仿真、MCP 协议和内置提示词选择并运行构建、自检及领域回归。用于工程开发和审查，不用于操作用户电路。
---

# 验证原生改动

从仓库根目录运行。先查 [构建说明](../../../docs/BUILDING.md) 和 [CTest 注册条件](../../../CMakeLists.txt)。核对当前 checkout、生成器与 SDL 来源，不复用其他工作树或 Windows 的缓存。

## 构建和自检

下例适用于 Linux Bash，`s` 为已安装 SDL3 与 SDL3_ttf 的同一绝对前缀。系统查找时可省略前缀，使用仓库 external 源码时换成 `-DDE_VENDOR_SDL=ON`。记录生成的 `b`，后续步骤沿用。

```bash
b=$(mktemp -d /tmp/pv-build.XXXXXXXX)
cmake -S . -B "$b" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_PREFIX_PATH="${s:?set SDL prefix}"
cmake --build "$b" --parallel 2
exe="$b/ProtoVirtuo"
isolated=.agents/skills/pv-verify/scripts/isolated.sh
bash "$isolated" "$exe" --selftest
ctest --test-dir "$b" -N
```

[隔离脚本](scripts/isolated.sh) 为一次非显示命令创建临时数据目录，退出时清理并传递退出码。日志留在外部。不要用它包裹 GUI 或真实附着。构建失败后禁止拿旧程序验收。

## 依据行为选测试

从下表选择测试名，用 `env -u PV_DOCUMENT_OPERATIONS_DIR ctest --test-dir "$b" --output-on-failure --no-tests=error -R '^pv_contract_'` 这样的命令执行。逐项核对注册和执行清单，正则命中部分用例仍可能漏项。共享模型、构建或存储边界改动扩大到完整相关套件。

| 行为 | 检查 |
| --- | --- |
| 格式、契约、迁移 | `pv_contract_types`、`pv_contract_examples`、`pv_json_roundtrip`、`pv_storage`、`pv_appdata_migration`，检查旧 .dez 读取、.pvt 往返及失败后原数据 |
| 资源、模板、导入 | `pv_resource_*`、`pv_template`、`pv_builtin_templates`、`pv_placement`、`pv_fritzing_*`、`pv_assembly`、`pv_catalog_bundle`，覆盖冲突和拒绝路径 |
| 连通性和电气模型 | `PV_TEST_SDL_PREFIX="$s" bash tests/connectivity/run.sh`、`pv_electrical`，对照独立连接图和仿真断言 |
| MCP 与命令服务 | `pv_mcp_*`，按 [契约说明](../../../tests/mcp_contract/README.md) 用 `python3 -B tests/mcp_contract/run.py "$b"` 检查拒绝、重复操作和版本变化 |
| 随程序分发的 skills/ | 保持 [CMake 清单](../../../cmake/AgentSkills.cmake) 的单行描述格式，重建后跑 `pv_mcp_discovery` 核对实际返回文本和示例参数 |
| UI 文案 | 同步 i18n/en.json、i18n/zh-CN.json，运行 `python3 tools/i18n_check.py --strict`，检查占位符和实际显示 |

Python、原生存储目标和 SDL 前缀影响注册。尤其 `pv_electrical` 依赖 CMAKE_PREFIX_PATH，`pv_assembly` 即使已注册也需要有效前缀。缺项追查依赖并单列结果。涉及可见状态、资源管理或 live 会话时继续 [Headless 验收](../pv-headless/SKILL.md)。
