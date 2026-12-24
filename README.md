# UsageWidget

**中文** | [English](README.en.md)

超轻量级 Windows 原生 Win32 桌面悬浮窗，用于实时监控常见 AI 编程/对话工具的额度与 API 余额。

- **单文件、零运行时依赖**：原生 C++ / Win32 + WinHTTP + WIC，静态 CRT 编译，体积约 **340 KB**。
- **极低系统占用**：开启 Windows 效率模式（EcoQoS）并禁用本进程输入法注入（避免输入法 DLL 拖高内存），空闲时专用工作集约 **2.3 MB**，空闲 CPU 接近 **0%**。
- **高对比度视觉体验**：基于 `UpdateLayeredWindow` + 双底色 Alpha 恢复合成，调整**背景透明度**时文字与进度条始终保持 100% 锐利不透明。

---

## 功能特性

- **多数据源支持**（统一每 5 分钟自动刷新，双击随时手动刷新）：
  | 服务 | 数据来源 | 说明 |
  | --- | --- | --- |
  | **Codex** | 实时接口 `chatgpt.com/backend-api/wham/usage`（失败自动回退 `~/.codex/sessions` 本地日志） | 显示 5 小时与每周剩余额度及重置倒计时 |
  | **Antigravity** | 官方 CLI `agy usage --json` | 显示 `Gemini 5小时 / 每周`、`Claude 5小时 / 每周` |
  | **Meta Muse** | CLI `muse usage --json`（可在 ini 自定义命令） | 默认隐藏，需本机登录 `muse` CLI |
  | **DeepSeek** | 官方 API `api.deepseek.com/user/balance` | 显示账户余额、赠送与充值明细（可选 `Budget` 显示比例条） |
  | **Claude** | OAuth 接口 `api.anthropic.com/api/oauth/usage` | 仅适用于 Claude Pro / Max / Claude Code 订阅账户 |
- **右键菜单即改即生效**：
  - 勾选显示/隐藏任意模型（至少保留 1 项可见）
  - **排序**：上移 / 下移 / 置顶 / 置底（自动保存至 `[General] Order=`）
  - **浅色主题（白底黑字）** / 深色主题切换
  - **背景图片**：基于 WIC 支持 PNG / JPG / BMP / WebP，等比铺满居中裁剪
  - **背景不透明度**：`100%` / `85%` / `70%` / `50%` / `30%` / `15%` / `0%`（仅背景透明，前景文字不透明）
  - **语言 / Language**：中文（默认）/ English 全界面即时切换
  - 窗口置顶、开机自启、打开配置文件、打开程序目录
- 整窗任意位置拖动，自动记忆窗口位置与 DPI 缩放。

---

## 使用方法

1. 从 [Releases](https://github.com/KaN9M1/UsageWidget/releases) 下载 `UsageWidget.exe`，放入任意文件夹双击运行即可（首次启动会自动生成 `UsageWidget.ini`）。
2. 如需监控以下服务，请完成对应配置（改完双击小部件刷新）：
   - **Codex**：本机已登录 Codex 即可自动读取 `%USERPROFILE%\.codex\auth.json`。
   - **Antigravity**：安装并登录 Antigravity CLI（`agy` v1.5.22+）。
   - **Meta Muse**：安装并登录 `muse` CLI，或在 `UsageWidget.ini` 的 `[Muse] Command=` 中修改命令。
   - **DeepSeek**：在 `UsageWidget.ini` 的 `[DeepSeek]` 段填写 `ApiKey=`，或设置环境变量 `DEEPSEEK_API_KEY`（推荐，避免明文写入配置文件）。
   - **Claude**：运行 `claude login` 生成 `%USERPROFILE%\.claude\.credentials.json`，或在 `[Claude]` 段填写 `AccessToken=` / 设置环境变量 `CLAUDE_CODE_OAUTH_TOKEN`。

> **隐私说明**：所有凭据仅在本地读取并直接发送至对应服务官方域名，不会上传到任何第三方服务器；`UsageWidget.ini` 与 `raw_*.txt` 均已被 `.gitignore` 忽略。

---

## 从源码构建

需要 Windows 10/11 及 Visual Studio 2019 / 2022（安装“使用 C++ 的桌面开发”工作负载）。

```bat
build.bat
```

脚本会通过 `vswhere.exe` 自动定位 MSVC 工具链并生成 `UsageWidget.exe`。

---

## 已知限制与说明

- Codex 的 `wham/usage` 与 Claude 的 `api/oauth/usage` 为非公开内部接口，若官方变更路径或格式，可能失效（Codex 会自动回退读取本地会话日志并标注来源）。
- Claude 接入仅支持 Pro / Max / Claude Code 订阅账户，不适用于普通按量付费的 Anthropic API Key（官方无公开余额查询接口）。
- 程序不自动刷新过期的 OAuth `refresh_token`；登录失效时使用一次对应客户端或重新登录后双击刷新即可。

---

## 许可证

本项目采用 [MIT + NO CLAUDE License (MITNC-1.0)](LICENSE)（SPDX: `LicenseRef-MITNC-1.0`），属于源码可用（source-available）协议。
