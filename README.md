<div align="center">

<img src="assets/icon.png" width="84" alt="UsageWidget Icon" />

# UsageWidget

**中文** | [English](README.en.md)

超轻量级 Windows 原生 Win32 桌面悬浮窗，直观监控常见 AI 编程 / 对话工具的额度与 API 余额。

![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11-0078D4?style=flat-square)
![Language](https://img.shields.io/badge/C%2B%2B-Win32%20%7C%20WinHTTP%20%7C%20WIC-555555?style=flat-square)
![Size](https://img.shields.io/badge/Binary-~380%20KB-2ea44f?style=flat-square)
![Memory](https://img.shields.io/badge/RAM-~2.4%20MB-2ea44f?style=flat-square)
![License](https://img.shields.io/badge/License-MITNC--1.0-orange?style=flat-square)

[下载最新版本 (Releases)](https://github.com/KaN9M1/UsageWidget/releases/latest) · [功能特性](#功能特性) · [云端中转站（可选）](#云端中转站可选) · [Meta Muse 定时任务方案](#meta-muse-数据来源与定时任务方案) · [从源码构建](#从源码构建)

</div>

---

## 界面预览

<table>
  <tr>
    <td align="center" width="50%">
      <img src="assets/preview-compact-dark.png" width="240" alt="Compact View Dark" /><br />
      <sub><b>精简浏览（深色）</b>（面积缩减 70%+，点击 ▴ 展开）</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/preview-compact-en.png" width="240" alt="Compact View Light English" /><br />
      <sub><b>精简浏览（浅色 + 英文）</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="assets/preview-dark.png" width="290" alt="Dark Theme" /><br />
      <sub><b>深色主题展开</b>（点击右上角 ▾ 收起）</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/preview-light.png" width="290" alt="Light Theme" /><br />
      <sub><b>浅色主题</b>（白底黑字）</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="assets/preview-alpha.png" width="290" alt="Background Opacity 50%" /><br />
      <sub><b>仅背景半透明 50%</b>（前景文字 100% 锐利不透明）</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/preview-bg-en.png" width="290" alt="Custom Background & English" /><br />
      <sub><b>自定义背景图 + 英文界面</b></sub>
    </td>
  </tr>
</table>

<sub>* 说明：左下、右下预览图中的棋盘格仅为导出预览时用于演示半透明区域；实际桌面运行会直接透出你的壁纸或下层窗口。</sub>

---

## 功能特性

- **单文件、零运行时依赖**：原生 C++ / Win32 + WinHTTP + WIC，静态 CRT 编译，体积仅约 **380 KB**。
- **极低系统占用**：开启 Windows 效率模式（EcoQoS）并禁用本进程输入法注入（避免输入法 DLL 拖高内存），空闲时专用工作集约 **2.4 MB**，空闲 CPU 接近 **0%**。
- **仅背景透明 + 抗锯齿圆角**：基于 `UpdateLayeredWindow` + 双底色 Alpha 恢复合成，调整**背景不透明度**时文字、数字与进度条始终保持 100% 锐利不透明。
- **支持 5 种数据源**：

  | 服务 | 数据来源 | 显示内容 |
  | --- | --- | --- |
  | **Codex** | 实时接口 `chatgpt.com/backend-api/wham/usage`（失败自动回退 `~/.codex/sessions` 本地日志） | `5小时` / `每周` 剩余百分比与重置倒计时 |
  | **Antigravity** | 官方 CLI `agy usage --json` | `Gemini 5小时 / 每周`、`Claude 5小时 / 每周` |
  | **Meta Muse** | CLI `muse usage --json`，或通过定时任务读取本地 `muse-usage.json` | `每周`（含重置倒计时）与 `永久`（含剩余 / 总 token） |
  | **DeepSeek** | 官方 API `api.deepseek.com/user/balance` | 总余额（`¥` / `$`）、赠送与充值明细（可选 `Budget` 显示比例条） |
  | **Claude** | OAuth 接口 `api.anthropic.com/api/oauth/usage` | 仅适用于 Claude Pro / Max / Claude Code 订阅账户 |

- **右键菜单即改即生效**（全部自动持久化到 `UsageWidget.ini`）：
  - **精简浏览 / 展开**：点击窗口右上角 `▾` / `▴` 按钮或右键勾选一键切换，自动锚定屏幕边缘防止跑出屏幕
  - **刷新间隔**：快捷切换 `1 / 3 / 5 / 10 / 15 / 30 / 60` 分钟（双击窗口随时手动刷新）
  - **显示开关**：勾选显示 / 隐藏任意服务（至少保留 1 项可见）
  - **自定义排序**：上移 / 下移 / 置顶 / 置底（`[General] Order=`）
  - **外观**：深色主题 / 浅色主题（白底黑字）、自选背景图片（PNG / JPG / BMP / WebP，等比铺满裁剪）、背景不透明度（`100%` ~ `0%`）
  - **语言 / Language**：中文（默认）/ English 全界面即时切换，无需重新请求接口
  - 窗口置顶、开机自启、打开配置文件、打开程序目录
- **可选云端额度中转上传（`[Relay]`）**：支持将本机采集到的非敏感额度摘要在后台静默上传至自建中转站（默认关闭，失败指数退避重试、不弹窗不阻塞），便于 Muse 或其他客户端按需拉取全平台额度汇总。
- 整窗任意位置可拖动，自动记忆窗口位置与每显示器 DPI 缩放。

---

## 使用方法

1. 从 [Releases](https://github.com/KaN9M1/UsageWidget/releases/latest) 下载 `UsageWidget.exe`，放入任意文件夹双击运行即可（首次启动会自动生成 `UsageWidget.ini`）。
2. 按需配置各数据源（修改保存后双击小部件即可刷新）：
   - **Codex**：本机已登录 Codex 时自动读取 `%USERPROFILE%\.codex\auth.json`。
   - **Antigravity**：安装并登录 Antigravity CLI（`agy` v1.5.22+）。
   - **Meta Muse**：见下方 [Meta Muse 数据来源与定时任务方案](#meta-muse-数据来源与定时任务方案)。
   - **DeepSeek**：在 `[DeepSeek]` 中填入 `ApiKey=`，或设置环境变量 `DEEPSEEK_API_KEY`（推荐，避免明文写入配置文件）。可选设置 `LowBalance=10` 与 `Budget=0`（`>0` 时同时显示比例条）。
   - **Claude**：运行 `claude login` 生成 `%USERPROFILE%\.claude\.credentials.json`，或在 `[Claude]` 填入 `AccessToken=` / 设置环境变量 `CLAUDE_CODE_OAUTH_TOKEN`。

> **隐私说明**：所有账号凭据仅在本地读取并直接发送至对应服务官方域名，绝不会上传到第三方服务器或自建中转站（可选 `[Relay]` 仅上传额度百分比、余额与重置时间等非敏感字段）。`UsageWidget.ini`、`raw_*.txt`、`muse-usage.json` 与 `*.env` 均已加入 `.gitignore`。

---

## 云端中转站（可选）

仓库内置了零依赖 Python 3 额度中转服务（见 [relay/README.md](relay/README.md)）及 Muse 汇总对接文档（见 [relay/MUSE_INTEGRATION.md](relay/MUSE_INTEGRATION.md)），支持一键部署（Caddy 自动 HTTPS 或 Cloudflare Tunnel）、读写双密钥隔离、按来源及昼夜双档过期（`stale`）判定。

在 `UsageWidget.ini` 末尾追加以下配置即可开启后台静默上传（仅需写密钥 `WriteKey`）：

```ini
[Relay]
Url=https://usage.example.com
WriteKey=<你的 RELAY_WRITE_KEY>
UploadEnabled=1
UploadIntervalMinutes=5
ExcludeSources=
```

---

## Meta Muse 数据来源与定时任务方案

`UsageWidget` 本身只提供一种 Muse 读取入口：执行 `UsageWidget.ini` 中 `[Muse] Command=` 指定的命令并解析其输出的 JSON（优先走专用 `ExtractMuse` 提取 **`每周`** 与 **`永久`**，若格式变动不含 `weekly` / `permanent` 字段则回退通用启发式解析）。

因此实际使用时可以通过 **两种方式** 给它提供 JSON：

### 方式一：调用本机 `muse` CLI（需完成 CLI 登录）

```ini
[Muse]
Enabled=1
Command=muse usage --json
```

### 方式二：通过 Meta Muse 定时任务自动更新本地 JSON（绕开 CLI 登录）

如果本机 `muse login` 因网页端 OAuth 或代理原因难以完成，可以让具备本地文件写入能力的 Meta Muse 定时任务定期查询你的额度，并写入小部件目录下的 `muse-usage.json`，再让小部件直接读取该文件：

```ini
[Muse]
Enabled=1
Command=cmd /c type "C:\你的目录\UsageWidget\muse-usage.json"
```

小部件支持的 JSON 结构示例：

```json
{
  "plan": "free",
  "usedPercent": 24,
  "remainingPercent": 76,
  "weeklyReset": "2026-12-30 01:41 HKT",
  "weekly": {
    "usedPercent": 24,
    "remainingPercent": 76,
    "reset": "2026-12-30 01:41 HKT"
  },
  "permanent": {
    "usedPercent": 0,
    "remainingPercent": 100,
    "remainingTokens": 4000000000
  }
}
```

> **提示词示例**（可直接发给 Meta Muse 用于创建定时任务，请将路径替换为你的实际目录）：
>
> ```text
> 请创建一个每 30 分钟运行一次的定时任务：查询我当前 Meta Muse 账号的每周额度与永久额度（包括套餐类型、已用/剩余百分比、每周重置时间及永久剩余 tokens），并将结果以如下单行 JSON 格式覆盖写入本地文件 "C:\你的目录\UsageWidget\muse-usage.json"（仅输出合法 JSON，不要包含 Markdown 代码块或多余说明）：
> {"plan":"free","usedPercent":24,"remainingPercent":76,"weeklyReset":"2026-12-30 01:41 HKT","weekly":{"usedPercent":24,"remainingPercent":76,"reset":"2026-12-30 01:41 HKT"},"permanent":{"usedPercent":0,"remainingPercent":100,"remainingTokens":4000000000}}
> 若返回中直接包含 totalTokens 字段，请一并保留；重置时间请带明确时区缩写（如 HKT / UTC）。
> ```

<sub>* 数值说明：若 JSON 未提供 `totalTokens` / `limitTokens` 字段且 `remainingPercent > 0`，小部件会按 `remainingTokens / (remainingPercent / 100)` 反推显示总值（如 `4B / 4B`）；当剩余百分比为整数且非 100% 时可能存在 ≤1% 的舍入误差。此外，`muse-usage.json` 已被 `.gitignore` 忽略，不会被误提交。</sub>

---

## 从源码构建

需要 Windows 10/11 及 Visual Studio 2019 / 2022（安装「使用 C++ 的桌面开发」工作负载）。

```bat
build.bat
```

脚本会通过 `vswhere.exe` 自动定位 MSVC 工具链并编译生成 `UsageWidget.exe`。

---

## 已知限制与说明

- Codex 的 `wham/usage` 与 Claude 的 `api/oauth/usage` 为非公开内部接口，若官方变更路径或格式可能失效（Codex 会自动回退读取本地会话日志并标注来源）。
- Claude 接入仅支持 Pro / Max / Claude Code 订阅账户，不适用于普通按量计费的 Anthropic API Key（官方无公开余额查询接口）。
- 程序不自动刷新过期的 OAuth `refresh_token`；登录失效时使用一次对应客户端或重新登录后双击刷新即可。

---

## 许可证

本项目采用 [MIT + NO CLAUDE License (MITNC-1.0)](LICENSE)（SPDX: `LicenseRef-MITNC-1.0`），属于源码可用（source-available）协议。
