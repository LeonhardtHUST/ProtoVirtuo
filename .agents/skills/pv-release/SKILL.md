---
name: pv-release
description: 清点 ProtoVirtuo 上次发布以来的差异，准备版本、审核桌面归档、跟踪 GitHub Release 并回读。按请求区分只读审核、候选准备和实际发布。
---

# 发布 ProtoVirtuo

## 只读清点

1. 从目标仓库的正式发布记录确认上一版标签及提交。不要根据本地最大标签猜测。无法核实则说明基线假设。运行 [清点脚本](scripts/inventory.sh)，例如已确认上一版为 v1.0.0 时从根目录执行 `bash .agents/skills/pv-release/scripts/inventory.sh v1.0.0`。脚本只读本地 Git，要求基线为 HEAD 祖先。历史不全或分支分叉时先查明原因。
2. 分开记录已提交增量、暂存、未暂存和未跟踪输入。按提交核查中途删除的内容与合并差异。清点输出留在本地，报告只摘录脱敏结论。仅请求审核时交付变更、风险和缺项。
3. 沿改动追到对外行为、构建、许可证和产物。仅在内容摘要、用途、依赖和检查规则均未变时复用既有证据。按 [原生回归](../pv-verify/SKILL.md) 和 [Headless 验收](../pv-headless/SKILL.md) 选择测试。跨平台构建或打包变化应扩大验证范围。

## 准备候选

- 核对 [CMake 项目版本](../../../CMakeLists.txt)、[kAppVersion](../../../src/doc.h) 和目标 vX.Y.Z。区分应用版本、文件格式和 MCP 协议版本。按实际变化更新 [发布说明](../../../.github/release-notes.md)、README.md、README.en.md 和 README.zh-CN.md，注明兼容性与已知限制。
- 在 [Build](../../../.github/workflows/build.yml) 核对触发器、平台、资产名和上传范围。确认候选 SHA 包含预期修改。对照 AGENTS.md 的外发检查，逐项核实真实归档目录、可执行文件、字体、示例和声明。排除 .agents、AGENTS.md、测试证据及私有数据。源码导出另查 git archive。
- 只要求准备时交付候选状态和未验证项。推送 v 开头的标签和手动 Build 填写 release 均会发布。即使留空，在 v 标签引用上运行仍可能发布。推送 main 还会触发独立的 [Pages](../../../.github/workflows/pages.yml) 部署。

## 获授权后发布和回读

确认目标远端、标签、SHA 和版本。检查同名标签、Release 和在途运行，选择一种触发方式。结果未知先回读，避免重复触发或覆盖已有发布。

跟踪对应 SHA 的桌面、Android 构建及发布任务至终态。iOS 仅在本地按需构建。若标签复用了同一提交的构建产物，回读来源运行的 SHA、结论和三份附件。核对远端标签解析出的提交、标题、正文和附件。当前桌面附件应为 ProtoVirtuo-macOS.zip、ProtoVirtuo-Windows-x64.zip、ProtoVirtuo-Linux-x86_64.tar.gz。回下载到私有临时目录，逐包检查内容并记录 SHA-256，与可得的同次构建摘要比对。按实际平台报告启动或安装验证，单列失败任务、缺失资产和未测平台。
