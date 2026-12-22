## 在 AI 面板中接入 MCP，并修复 Windows 启动

AI 面板新增 **MCP** 标签页。它可以显示并复制供 Claude Desktop、Cursor 等客户端使用的手动配置；也可以把引导提示词直接发送到当前 AI 对话，在本次运行中临时接入 ProtoVirtuo 的 MCP 工具，不修改命令行工具的全局配置。Claude Code 会话会继续当前对话。

修复 Windows 上通过 pnpm 或 npm 安装的 Claude Code、Codex 启动失败并提示“不是有效的 Win32 应用程序”的问题。应用现在会跳过无扩展名的 shell 启动脚本，解析 `.cmd`/`.bat` 包装脚本并直接启动原生程序或 Node 脚本，同时保留启动参数和 `NODE_PATH`。

详见 [MCP 指南](https://github.com/LeonhardtHUST/ProtoVirtuo/blob/v1.4.0/docs/MCP.md)。

## 下载与兼容性

下方提供 macOS、Windows x64 和 Linux x86_64 桌面包，均未签名。也可使用[网页编辑器](https://leonhardthust.github.io/ProtoVirtuo/app/)。工程格式和 VEP/1 协议保持不变，仍可打开旧版 .dez 文件。

ProtoVirtuo 采用 GPL-3.0-only。原项目的 MIT 声明和第三方许可见安装包内的 LICENSE、CREDITS.md 和 THIRD_PARTY_NOTICES.md。
