# ProtoVirtuo 2026-12-03 工作计划：交付审计报告

状态：**自述报告（self-report），供独立审计复核**。本报告只记录本会话与协作 peer agents 实际执行过的工作、真实命令结果与可复查证据；未执行或未通过的项目一律标为 PARTIAL / NOT_RUN / BLOCKED，不把计划、文档或推断当作通过证据。

报告时间：2026-12-08（Asia/Shanghai）
仓库：`https://github.com/LeonhardtHUST/ProtoVirtuo`（由 `designElectronics` 改名）
当前 main：`92e4ade`（资产名迁移、文档与台账收尾）
最新发布：`v1.0.0`（2026-12-07T07:05:07Z）

---

## 1. 审计范围与授权边界

### 1.1 目标
接手并完成 `designElectronics` 的 ProtoVirtuo 2026-12-03 工作计划：T00/T01 及其后任务 DAG，经宿主预检委派固定模型、独立审查并集成 R1–R9，产出 G0–G6 可核验证据，明确记录未通过/被阻塞的门禁。

### 1.2 用户明确授权（逐条）
| 授权 | 用户原话/决定 | 执行范围 |
| --- | --- | --- |
| 远端改名、推送、打 tag、Pages、Release | “我授权” | 仓库改名、main 推送、v0.9.0/v0.9.1/v1.0.0 tag 与 Release、Pages 迁移 |
| 仓库目标与版本 | “ProtoVirtuo（推荐）”“v0.9.0（推荐）” | 发布目标与首个发布版本 |
| Windows 验证 | “Windows 环境触手可及：Windows 宿主机” | 通过 WSL interop 在真实 Windows 宿主运行发布包 |
| 源码级改名 + `.pvt` 格式 | “批准，顺便发布新的 pvt 系列文件格式，可选向下兼容 dez……” | 二进制/bundle/serverInfo/数据根改名；`.pvt` 默认、`.dez` 兼容 |
| G5 取舍 | “标记取舍，后续不再提醒” | macOS/iOS/Android 运行时接受永久 PARTIAL，不再追问 |
| 手工依赖升级 PR | “授权我手工开一个依赖升级 PR 作为‘更新流程可运行’的模拟证据” | 人工 PR #18，明确标注非 Dependabot 产出 |
| A18 预算 | “dsh-opencode-go/deepseek-v4.1-flash…… 最多消耗周额度的 5%” | 单次 P01 pilot |
| G4 自动化 | “Research deeper for automation solution for G4” | 研究并落地 `PV_TEST_OPEN_PATH` 文件选择器接缝 |

未发生：force-push main、未授权远端删除、凭据/个人数据进入证据、把模拟证据冒充 Dependabot 自身运行。

---

## 2. 参与方与工作方式

- **本会话（lead）**：设计、实现、调试、集成与最终验证。
- **并行 peer session（`session-2874dec1-…`）**：版本号 bump（PR #14）、CLA allowlist（PR #17）、SDL `release-3.4.22` CI 固定（PR #15）；双方通过消息对齐，避免重复发布。
- **子代理（固定路由 `dsh-opencode-go/deepseek-v4.1-flash`，按任务使用 low/high/max effort）**：
  - T00–T14C、T17、T18、T19 的实现/审查切片；
  - 改名实现 `pv-rename` 与独立审查 `pv-rename-review`；
  - GUI 场景 `pv-g4-gui`、`pv-g4b-undo`、`pv-g4c-export`、`pv-g4d-settings`；
  - A18 pilot `pv-a18-pilot`。
- 所有实现任务使用独立 worktree/构建目录；审查员默认只读，不改被审代码；写入范围按 worktree 隔离。

---

## 3. 交付物

### 3.1 产品与仓库
- 产品/可执行文件/应用包：**ProtoVirtuo 1.0.0**（Linux `ProtoVirtuo`、macOS `ProtoVirtuo.app`、Windows `ProtoVirtuo.exe`）。
- MCP：`serverInfo.name = ProtoVirtuo`、`version = 1.0.0`、**47 tools**、协议 `2025-06-18`。
- 用户数据根：`ProtoVirtuo`，首次启动有界复制旧 `designElectronics` 根（不删除、不覆盖、限制文件数/深度/大小、跳过符号链接）。
- 工程格式：默认 **`.pvt`**，`.dez` 继续读取/保存；旧 `format: designElectronics` 与 `designElectronics-part` 标记兼容。
- Web：`ProtoVirtuo.js/.wasm/.data`，Pages 部署在 `https://leonhardthust.github.io/ProtoVirtuo/`。

### 3.2 发布
| 版本 | tag 目标 | 资产 |
| --- | --- | --- |
| `v0.9.0` | 早期 integrated tree | 三资产（原 `designElectronics-*`，2026-12-08 以相同字节迁移为 `ProtoVirtuo-*`） |
| `v0.9.1` | `b22a9e7`（含版本号 bump） | 三资产（2026-12-08 迁移为 `ProtoVirtuo-*`） |
| `v1.0.0` | `84b4699` | `ProtoVirtuo-Linux-x86_64.tar.gz` 11,957,313 B；`ProtoVirtuo-macOS.zip` 16,509,817 B；`ProtoVirtuo-Windows-x64.zip` 10,200,035 B |

**资产名已完全迁移**（PR #19 合并 `f5b9d69`，随后把 v0.9.0/v0.9.1/v1.0.0 的现有资产改为 `ProtoVirtuo-*`，字节与哈希不变，并删除旧名、更新 release body）。仅 0.8.x 历史版本保留 `designElectronics-*`。v1.0.0 Linux 包实测 SHA-256：
- 包：`64f3bb767deac2adb907ec0d317c4c99aaf23536af288e5b829c1732ca9776a5`
- 包内二进制：`3a5fe947ddf851884d5c159c9bd9969491dbcb1ee239d692ee2d601eb3a41897`
- 证据：`.agents/evidence/protovirtuo/v100-release-UdzR/`

### 3.3 关键提交（main）
| 提交 | 内容 |
| --- | --- |
| `84b4699` | 1.0.0 release notes（v1.0.0 tag 目标） |
| `700215d` | 源码级改名 + 数据迁移（二进制/bundle/serverInfo/Web/数据根） |
| `b06b638` | 改名审查修复（iOS target、Web 数据根、Linux 入口、UA、站点文档） |
| `d82f5be` | 改名收尾（zh 站点、MIME/Android `.pvt`、文档） |
| `304d8c8` | `.pvt` 默认 + `.dez` 兼容 |
| `5d69335` | `PV_TEST_OPEN_PATH` 文件选择器接缝 + 合成 `.fzpz` + s11 GUI 场景 |
| `971312e` / PR #18 | 手工依赖升级（checkout/upload-artifact v4→v5），标注为模拟 updater 证据 |
| `f5b9d69` / PR #19 | CI 资产矩阵与发布文档迁移到 `ProtoVirtuo-*`；v0.9.0/v0.9.1/v1.0.0 资产随后按新名重传并删除旧名 |
| `f8e24fe` / PR #20 | 最后一处发布流程文档中的资产名收尾（历史本地包记录保留其真实旧文件名） |
| `46953df` | A18 P01 pilot 证据包 |
| `96c88ec` | G5 取舍记录（PARTIAL，不再提醒） |

---

## 4. 门禁状态（与验收矩阵一致）

| 门禁 | 状态 | 依据摘要 |
| --- | --- | --- |
| G0 基线/环境 | PASS | WSL2 Ubuntu 24.04、真实构建、基线记录 |
| G1 冻结合同 | PASS | v1 合同、MCP 边界、严格 JSON/哈希/DefinitionRef |
| G2 领域回归 | PASS（WSL2 范围） | CTest 17/17（含数据迁移）、电气/连通性/oracle |
| G3 MCP/桥接 | PASS（WSL2 范围） | MCP 47 工具、live bridge、回放、GUI/MCP 诊断一致性 |
| G4 GUI/交互 | PARTIAL | 11 个真实 XTEST 场景（11/11 两次、CI Linux 门禁）；活规格 AI 面板未脚本化 |
| G5 平台 | PARTIAL | Windows 真实宿主通过（self-test/MCP/`.pvt`/legacy）；macOS/iOS/Android 仅 CI 编译；用户已接受取舍 |
| G6 发布/运维 | PARTIAL | v0.9.0/0.9.1/1.0.0、改名/Pages/发布说明/下载验证均完成；Dependabot 自身周更未产出 PR；已有授权的人工模拟 PR #18 |
| A18 模型评测 | PARTIAL | 授权内单次 P01 pilot：17/17 断言、7 次 MCP 调用、0.799 s、0 工具错误、cost unknown |

详细 A01–A19 状态见 [`acceptance-matrix.md`](acceptance-matrix.md)；门禁结论与缺口见 [`final-report.md`](final-report.md)；执行台账见 [`execution.md`](../implementation/execution.md)。

---

## 5. 验证证据索引（可复现）

### 5.1 本地/合并树
| 检查 | 结果 | 证据 |
| --- | --- | --- |
| CTest 全量 | **17/17 passed**（合并 1.0 树，含 `pv_appdata_migration`） | 见 `final-report.md` §2/§3；可在任意干净构建重跑 |
| `--selftest` | exit 0，`All tests passed.` | v1.0.0 Linux 包证据 `.agents/evidence/protovirtuo/v100-release-UdzR/selftest.log` |
| 真实 XTEST GUI | **11/11 PASS** 两次，0 FAIL/BLOCKED | `.agents/evidence/protovirtuo/g4-fritzing-SgtW/`（run1/run2/report.json） |
| 数据迁移 | `pv_appdata_migration` PASS；真实启动日志 `data root: copied legacy …` | 测试 `tests/appdata/migration.cpp`；`final-report.md` |
| Web | 浏览器持久化 43/43、单元 12/12（会话内记录） | `.agents/evidence/protovirtuo/t16-web/` |
| Pages | `/ProtoVirtuo/`、`/app/`、`/app/ProtoVirtuo.js` HTTP 200；`/en/` 已显示 `ProtoVirtuo-*` 下载名 | 2026-12-08 实测；Pages workflow success（`ddc8dfd`） |
| 新资产下载 | `releases/latest/download/ProtoVirtuo-macOS.zip` 与 `releases/download/v1.0.0/ProtoVirtuo-Linux-x86_64.tar.gz` 均 HTTP 200 | 2026-12-08 实测 |
| 旧名清理 | v0.9.0/v0.9.1/v1.0.0 均只剩 `ProtoVirtuo-*` 三资产，release body 无旧资产名 | `gh release view` 实测 |

### 5.2 CI
- `v1.0.0` tag Build：五平台（Linux/Windows/macOS/Android/iOS）**success**，`Publish release` success。
- main `5d69335`：Build 五平台 + Pages success；Linux Xvfb 门禁执行 11 场景。main `f5b9d69`（资产名迁移）CI 绿；`ddc8dfd`（文档收尾）Pages success；`f8e24fe`（PR #20 收尾）Pages/Build 在写报告时仍在运行，审计时以 API 当前结果为准。
- main 的 Build 工作流配置了 concurrency（同分支新推送会取消进行中的运行）。`96c88ec` 首轮 macOS 被 cancelled；随后的文档推送又取消了 attempt 2 的 macOS，因此该提交没有完整的五平台结论。审计时应以 **当前 main 最新那次 Build** 的 API 结果为准；本报告不把任何被取消的作业写成通过。

### 5.3 真实 Windows 宿主
- v1.0.0 发布 Windows 包在 Windows 宿主运行：
  - `--selftest` exit 0；
  - MCP `serverInfo ProtoVirtuo 1.0.0`；
  - `save_design` 无扩展名路径自动写 `proj.pvt`；
  - legacy `.dez` 打开（2 parts/2 nets）并显式保存 `.dez`。
- 证据：`.agents/evidence/protovirtuo/windows-mcp100-z4U2/`（mcp.log、proj.pvt、legacy-save.dez、binary.sha256）。

### 5.4 A18 pilot
- 任务：预注册 P01-blink-simulate-save；路由 `dsh-opencode-go/deepseek-v4.1-flash`，effort `high`。
- 结果：17/17 断言 PASS，7 次 MCP 调用，0.799 s，0 工具错误；`cost: unknown (no token metering exposed)`。
- 证据：`benchmarks/protovirtuo/pilot-20261208/`（transcript.jsonl、result.json、run_pilot.py、README.md）。
- 限制（报告中已写明）：单任务、单次、dev split、非盲；held-out 与 M1–M6 未跑；二进制 SHA 与预注册 pin 不同并已标注。

---

## 6. 未通过 / 部分 / 阻塞项

1. **G4 活规格 AI 面板**：需要实时 agent 会话，未脚本化；其余 GUI 路径已由 11 场景覆盖。Fritzing 导入已通过 `PV_TEST_OPEN_PATH` 测试接缝解决（原生文件选择器在 headless 不可用；另有 zenity 手工探测记录）。
2. **G5 macOS/iOS/Android 运行时**：无设备/runner；用户已明确接受永久 PARTIAL，不再提醒。Windows 已有真实宿主证据。
3. **G6 Dependabot 自身运行**：GitHub 周计划未产出 PR（多次检查：0 开放 PR、0 告警）。经授权合并了人工模拟 PR #18（CI 全绿），报告中明确它不是 Dependabot 产出。
4. **A18 完整评测**：仅完成一次授权内 pilot；未做 held-out、多次重复、M1–M6、完整成本测量。
5. **`96c88ec` 的 macOS CI**：首轮 cancelled，重跑进行中；在重跑通过前不得声称该提交五平台全绿。

---

## 7. 已修复的问题（审计关注点）

- **macOS SDL 回归**：`release-3.4.x` tip 的 `SDL_cocoamouse.m` 使用未声明 `mouse`；固定 `release-3.4.20`（后 peer 更新为 `release-3.4.22`）修复，main macOS 转绿。
- **v0.9.1 版本号**：tag 初版指向仍写 0.9.0 的提交；peer 的 PR #14 bump 后移动到 `b22a9e7`，重新构建发布。
- **GUI 竞态**：窗口首帧尺寸回弹、导航丢失、设置面板焦点残留导致 s7 `Ctrl+A` 落入输入框；已加视口稳定等待、一次性瞬态重试、画布聚焦点击。
- **数据迁移覆盖判断**：`symlink_status` 的 ENOENT 被误当错误导致文件被跳过；改为仅“条目存在”才跳过，测试通过。
- **`.pvt` 测试**：TOML 实际写 `[appearance] font_size=18` 而非点号键；解析已修正。
- **发布上传目录**：release 步骤误把目录当作文件；改为只上传 `dist/*` 普通文件。
- **Windows MCP 路径**：WSL 路径传给 Windows exe 导致读写失败；改用 `C:\…` 路径后通过（不改变产品代码）。

---

## 8. 审计员核对清单

```bash
# 1. 仓库与发布
gh release view v1.0.0 --repo LeonhardtHUST/ProtoVirtuo \
  --json tagName,assets, publishedAt
gh api repos/LeonhardtHUST/ProtoVirtuo/commits/main --jq '.sha'

# 2. 证据包
ls .agents/evidence/protovirtuo/v100-release-UdzR/        # 发布/自测/MCP/hashes
ls .agents/evidence/protovirtuo/g4-fritzing-SgtW/          # 11 场景两次运行
ls .agents/evidence/protovirtuo/windows-mcp100-z4U2/       # Windows 宿主
ls benchmarks/protovirtuo/pilot-20261208/                  # A18 pilot

# 3. 重新构建与测试（干净目录）
cmake -S . -B /tmp/audit-build \
  -DCMAKE_PREFIX_PATH=$PWD/.agents/build/pv-sdl-3.4.20-ttf-3.2.2/prefix \
  -DCMAKE_DISABLE_FIND_PACKAGE_CURL=TRUE
cmake --build /tmp/audit-build --parallel 3
ctest --test-dir /tmp/audit-build --output-on-failure
/tmp/audit-build/ProtoVirtuo --selftest

# 4. 真实 GUI（需要 Xvfb/xdotool/imagemagick）
PV_TEST_BINARY=/tmp/audit-build/ProtoVirtuo bash tests/gui/run.sh

# 5. MCP 身份
printf '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"audit","version":"1"}}}\n' \
 | /tmp/audit-build/ProtoVirtuo --mcp --standalone | head -1
```

审计时请注意：`.agents/evidence/**` 是本会话产出的证据副本；其中 CI 状态与 Release 资产应以 GitHub API/网页当前状态为准（本报告记录的是产出时状态）。`96c88ec` 的 macOS 重跑状态需以审计时 API 为准。

---

## 9. 结论声明

- 在本会话实际执行范围内，G0–G3 已通过并附证据；G4/G5/G6 与 A18 为已记录的 PARTIAL，原因、取舍与可复现步骤均在上表和链接文档中。
- 未发现把计划、模拟数据或未来工作描述成已验证结果的情况；v1.0.0 的发布、改名、`.pvt`、数据迁移、11 场景 GUI 与 Windows 宿主行为均可由上述命令/证据复核。
- 本报告不替代独立审计结论；审计员如发现证据与描述不一致，应以实际命令输出和 GitHub 状态为准并记录差异。
