# 本分支 GitHub Pages 部署指南

本指南适用于 `LeonhardtHUST/ProtoVirtuo`。站点默认打开中文首页，完整英文文档位于 `en/`。项目源自 [rORrEtboLt/designElectronics](https://github.com/rORrEtboLt/designElectronics)，本分支独立维护自己的站点。

首次部署前，分别确认 Pages 发布来源、工作流启用状态和远端分支的代码。等 Actions 中的 build 和 deploy 都成功后，再按第 3 节逐页验证，确认站点已上线。

> **品牌与迁移状态：** 仓库已改名为 `LeonhardtHUST/ProtoVirtuo`，Pages 路径为 `/ProtoVirtuo/`；所有 ProtoVirtuo 版本（v0.9.0/v0.9.1/v1.0.0）的发行资产均已改为 `ProtoVirtuo-*`；仅 0.8.x 历史版本保留 `designElectronics-*`（见 [BRAND_RENAME.md](BRAND_RENAME.md)）。

## 1. 设置发布来源

1. 进入本分支仓库的 **Settings → Pages → Build and deployment**。
2. 将 **Source** 从 **Deploy from a branch** 改为 **GitHub Actions**。即使当前分支显示为 `None`，也不要选择 `main /docs`。仓库没有保存编译后的 WASM，仅发布静态页面会导致编辑器无法加载。
3. 使用仓库管理权限保存设置。检查 **Settings → Actions → General**，确认组织策略允许使用 Pages 和工作流所需的 Actions。
4. 在 **Settings → Environments → github-pages** 确认允许从 `main` 部署。如果配置了 required reviewers，部署时需要人工批准。

## 2. 启用并运行工作流

1. 打开 **Actions**。如果此 fork 已停用所有工作流，先启用仓库工作流。
2. 打开 **Pages** 工作流。如果显示 disabled，点击 **Enable workflow**。
3. 按维护者的审核流程，将工作流、页面、CMake 配置和 WASM 源码的改动提交并推送到本仓库的 `main` 分支。更改 Pages 设置不会上传本地代码。即使手动运行，工作流也只构建所选远端分支上的代码。
4. 点击 **Run workflow → Branch: main → Run workflow**。此后每次推送到 `main` 都会触发发布。提交 pull request 不会自动发布。
5. 等 `build` 和 `deploy` 都成功后，从 `github-pages` 环境或 deploy 步骤中打开站点链接，按下节验证。

工作流使用 `contents: read`、`pages: write`、`id-token: write`，部署目标为 `github-pages`。构建通过 Emscripten 编译应用，确认 `.js`、`.wasm`、`.data` 非空后复制进 `docs/app/`；将根目录 `CREDITS.md`、`THIRD_PARTY_NOTICES.md`、`LICENSE` 一并复制到站点制品，然后使用官方 `upload-pages-artifact` 和 `deploy-pages` 发布。不要提交生成的二进制来绕过构建。

## 3. 预期地址与验证

下表按默认项目域名列出预期地址。部署后请逐一访问，确认页面可用。

| 入口 | 预期地址 |
| --- | --- |
| 中文首页 | `https://LeonhardtHUST.github.io/ProtoVirtuo/` |
| 中文兼容入口 | `https://LeonhardtHUST.github.io/ProtoVirtuo/zh/` |
| 完整英文文档 | `https://LeonhardtHUST.github.io/ProtoVirtuo/en/` |
| 网页编辑器 | `https://LeonhardtHUST.github.io/ProtoVirtuo/app/` |
| 嵌入预览 | `https://LeonhardtHUST.github.io/ProtoVirtuo/embed/#example=4&view=breadboard&sim=1` |
| 嵌入演示 | `https://LeonhardtHUST.github.io/ProtoVirtuo/embed/demo.html` |

项目的 basePath 为 `/ProtoVirtuo/`。页面图片、编辑器和加载器均使用相对地址。嵌入页通过 `../app/` 加载同一套 WASM。完整英文文档移至 `en/` 后仍可使用原有标签页、示例选择、主题、图片放大与分享示例。

1. 打开浏览器开发者工具的 Network 面板，刷新编辑器，确认 `app/ProtoVirtuo.js`、`app/ProtoVirtuo.wasm` 和 `app/ProtoVirtuo.data` 均返回 200。
2. 在编辑器里打开示例并运行仿真。再用嵌入页打开同一电路，确认可以跳转到编辑器。
3. 切换中英文页面，检查站点上的 `CREDITS.md`、`THIRD_PARTY_NOTICES.md` 和 `LICENSE` 能否打开。

向真实开发板上传程序、使用桌面 CLI 或 AI 工具以及部分 GitHub 功能都需要桌面环境。

## 4. 可选 GitHub CLI 配置

管理员也可以使用 GitHub CLI。安装并登录 `gh` 后，先查询本仓库的设置，确认账号权限再修改。请勿对上游仓库执行这些命令。

```sh
gh api repos/LeonhardtHUST/ProtoVirtuo/pages
gh workflow view pages.yml --repo LeonhardtHUST/ProtoVirtuo

# 仅当 Pages 尚未创建（GET 返回 404）时创建 Actions 模式
gh api --method POST repos/LeonhardtHUST/ProtoVirtuo/pages -f build_type=workflow

# 已存在但来源不正确时更新，而不是再次 POST
gh api --method PUT repos/LeonhardtHUST/ProtoVirtuo/pages -f build_type=workflow

gh workflow enable pages.yml --repo LeonhardtHUST/ProtoVirtuo
gh workflow run pages.yml --repo LeonhardtHUST/ProtoVirtuo --ref main
gh run list --repo LeonhardtHUST/ProtoVirtuo --workflow pages.yml
```

`404` 也可能表示当前身份无权限；请先确认身份和仓库访问权限。运行命令不会提交或推送本地文件。仓库 About 的 Website 如仍指向上游站点，应在本分支设置中改为本分支预期地址，但不能据此推断已部署成功。

## 5. 排障

- **Pages 尚未配置 / configure-pages 失败**：回到 Settings → Pages 确认 Source 为 GitHub Actions，而非 Deploy from a branch / None；检查管理员权限和 Pages 可用性。
- **无法 Run workflow / workflow disabled**：启用 fork Actions 和 Pages 工作流，确认远端 `main` 已包含 `workflow_dispatch`。
- **构建失败**：先看第一个出错步骤。检查 SDL/SDL_ttf 下载、Emscripten 安装与版本、CMake 和链接日志。Web 构建必须排除不支持的原生后端调用；若出现 SPICE CLI/selftest undefined symbols，应修复 WASM 源码护栏后重新构建，不能跳过编译只发布静态页面。
- **署名文件检查失败**：确认三个根目录文档均已提交到运行工作流的分支且非空，不要删除检查或修改版权归属以绕过失败。
- **deploy 权限失败 / 等待审核**：检查 `pages: write`、`id-token: write`，以及 `github-pages` 环境分支规则、required reviewers 和组织策略。
- **首页或子页面 404**：确认 deploy 成功、使用本分支域名和 `/ProtoVirtuo/` 项目路径，并等待 GitHub Pages 发布传播；不要访问原作者域名来替代本分支验证。
- **首页可打开但编辑器不加载**：检查三个 WASM 制品是否上传；不要使用 branch/docs 模式，也不要把 `/app/` 当作域名根路径。根据 Network 和 Console 的第一个错误排查。
- **图片、英文页、embed 路径错误**：保留目录相对地址和大小写。`en/`、`zh/` 到资源为 `../assets/`，embed 到应用为 `../app/`；变更仓库名或自定义域名时同步检查 canonical、示例链接和 basePath。
- **下载 404**：本分支 Releases 可能尚未发布对应资产，Pages 部署不会创建桌面发行包；查看本分支 Releases 或按构建指南自行编译。
