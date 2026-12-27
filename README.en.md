<div align="center">

<img src="assets/icon.png" width="84" alt="UsageWidget Icon" />

# UsageWidget

[中文](README.md) | **English**

An ultra-lightweight native Win32 desktop widget for Windows to monitor AI coding & chat quotas and API balances.

![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11-0078D4?style=flat-square)
![Language](https://img.shields.io/badge/C%2B%2B-Win32%20%7C%20WinHTTP%20%7C%20WIC-555555?style=flat-square)
![Size](https://img.shields.io/badge/Binary-~380%20KB-2ea44f?style=flat-square)
![Memory](https://img.shields.io/badge/RAM-~2.4%20MB-2ea44f?style=flat-square)
![License](https://img.shields.io/badge/License-MITNC--1.0-orange?style=flat-square)

[Download Latest Release](https://github.com/KaN9M1/UsageWidget/releases/latest) · [Features](#features) · [Cloud Relay (Optional)](#cloud-relay-optional) · [Meta Muse Scheduled JSON](#meta-muse-data-source--scheduled-json) · [Build from Source](#build-from-source)

</div>

---

## Screenshots

<table>
  <tr>
    <td align="center" width="50%">
      <img src="assets/preview-compact-dark.png" width="240" alt="Compact View Dark" /><br />
      <sub><b>Compact View (Dark)</b> (70%+ smaller, click ▴ to expand)</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/preview-compact-en.png" width="240" alt="Compact View Light English" /><br />
      <sub><b>Compact View (Light + English)</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="assets/preview-dark.png" width="290" alt="Dark Theme" /><br />
      <sub><b>Dark Theme Expanded</b> (click ▾ to collapse)</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/preview-light.png" width="290" alt="Light Theme" /><br />
      <sub><b>Light Theme</b> (White BG & Black Text)</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="assets/preview-alpha.png" width="290" alt="Background Opacity 50%" /><br />
      <sub><b>50% Background Opacity</b> (Foreground stays 100% crisp)</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/preview-bg-en.png" width="290" alt="Custom Background & English" /><br />
      <sub><b>Custom Background + English UI</b></sub>
    </td>
  </tr>
</table>

<sub>* The checkerboard in the bottom previews is only drawn by the snapshot exporter to illustrate transparency; on your desktop, your wallpaper or windows behind it show through directly.</sub>

---

## Features

- **Single file, zero runtime dependencies**: Native C++ / Win32 + WinHTTP + WIC, compiled with static CRT (~**380 KB**).
- **Minimal resource footprint**: Enables Windows EcoQoS efficiency mode and disables in-process IME injection (preventing IME DLL bloat). Idle private working set is ~**2.4 MB** with near **0%** idle CPU.
- **Background-only opacity + anti-aliased rounded corners**: Uses `UpdateLayeredWindow` with dual-background alpha recovery compositing so text, numbers, and progress bars remain 100% opaque while only the background becomes transparent.
- **5 supported providers**:

  | Service | Data Source | Displayed Metrics |
  | --- | --- | --- |
  | **Codex** | Live endpoint `chatgpt.com/backend-api/wham/usage` (falls back to `~/.codex/sessions` logs on failure) | `5h` & `Weekly` remaining % and reset countdown |
  | **Antigravity** | Official CLI `agy usage --json` | `Gemini 5h / Weekly` and `Claude 5h / Weekly` |
  | **Meta Muse** | CLI `muse usage --json`, or a local `muse-usage.json` updated by a scheduled task | `Weekly` (with reset countdown) & `Permanent` (remaining / total tokens) |
  | **DeepSeek** | Official API `api.deepseek.com/user/balance` | Balance (`¥` / `$`), bonus & top-up details (optional `Budget` bar) |
  | **Claude** | OAuth endpoint `api.anthropic.com/api/oauth/usage` | For Claude Pro / Max / Claude Code subscriptions only |

- **Live right-click menu** (persisted automatically to `UsageWidget.ini`):
  - **Compact / Expanded view**: Click the top-right `▾` / `▴` chevron or toggle from the menu; anchors to the nearest screen edges so it never clips off-screen
  - **Refresh interval**: `1 / 3 / 5 / 10 / 15 / 30 / 60` min presets (double-click to refresh immediately)
  - **Provider toggles**: Show / hide any service (keeps at least 1 visible)
  - **Custom order**: Move up / down / to top / to bottom (`[General] Order=`)
  - **Appearance**: Dark / Light theme, custom background image (PNG / JPG / BMP / WebP, cover-cropped), background opacity (`100%`–`0%`)
  - **Language / 语言**: Chinese (default) / English instant UI switch without re-fetching
  - Always on top, Run at startup, Open config file, Open program folder
- **Optional Cloud Relay Upload (`[Relay]`)**: Silently uploads non-sensitive quota snapshots in the background to your self-hosted relay (disabled by default, exponential backoff on failure, zero popups) so Muse or other clients can query a unified `/api/v1/summary`.
- Drag anywhere to move; remembers window position and handles per-monitor DPI scaling.

---

## Getting Started

1. Download `UsageWidget.exe` from [Releases](https://github.com/KaN9M1/UsageWidget/releases/latest), place it in any folder, and run it (`UsageWidget.ini` is created automatically on first launch).
2. Configure the providers you want to monitor (double-click the widget to refresh after changes):
   - **Codex**: Automatically reads `%USERPROFILE%\.codex\auth.json` when Codex is signed in locally.
   - **Antigravity**: Install and sign in to Antigravity CLI (`agy` v1.5.22+).
   - **Meta Muse**: See [Meta Muse Data Source & Scheduled JSON](#meta-muse-data-source--scheduled-json) below.
   - **DeepSeek**: Set `ApiKey=` under `[DeepSeek]` in `UsageWidget.ini`, or set the `DEEPSEEK_API_KEY` environment variable (recommended). Optional `LowBalance=10` and `Budget=0` (`>0` enables a ratio bar).
   - **Claude**: Run `claude login` to generate `%USERPROFILE%\.claude\.credentials.json`, or set `[Claude] AccessToken=` / `CLAUDE_CODE_OAUTH_TOKEN`.

> **Privacy**: Account credentials are only read locally and sent directly to each provider's official domain—never uploaded to any third party or self-hosted relay (the optional `[Relay]` uploads only non-sensitive quota percentages, balances, and reset timestamps). `UsageWidget.ini`, `raw_*.txt`, `muse-usage.json`, and `*.env` are excluded by `.gitignore`.

---

## Cloud Relay (Optional)

A zero-dependency Python 3 quota relay server is included in [relay/](relay/README.md) (with Muse summary integration guide in [relay/MUSE_INTEGRATION.md](relay/MUSE_INTEGRATION.md)), supporting one-click deployment (Caddy auto-HTTPS or Cloudflare Tunnel), separate read/write Bearer keys, and per-source / day-night `stale` detection.

Append the following section to `UsageWidget.ini` to enable silent background uploads (only `WriteKey` is needed):

```ini
[Relay]
Url=https://usage.example.com
WriteKey=<YOUR_RELAY_WRITE_KEY>
UploadEnabled=1
UploadIntervalMinutes=5
ExcludeSources=
```

---

## Meta Muse Data Source & Scheduled JSON

`UsageWidget` has a single Muse ingestion path: it runs the command configured under `[Muse] Command=` in `UsageWidget.ini` and parses the JSON output (preferring the dedicated `ExtractMuse` parser for **`Weekly`** and **`Permanent`**, with a generic heuristic fallback if those fields are absent).

You can feed that JSON in **two ways**:

### Option 1: Run `muse` CLI directly (requires CLI login)

```ini
[Muse]
Enabled=1
Command=muse usage --json
```

### Option 2: Auto-update a local JSON file via a Muse scheduled task

If local `muse login` fails due to browser OAuth or proxy issues, you can ask a Meta Muse scheduled task (with local file access) to periodically write your quota into `muse-usage.json` and point the widget at that file:

```ini
[Muse]
Enabled=1
Command=cmd /c type "C:\your\path\UsageWidget\muse-usage.json"
```

Expected JSON format:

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

> **Prompt example** (paste into Meta Muse to create a scheduled task; replace the path with your actual folder):
>
> ```text
> Create a scheduled task that runs every 30 minutes: check my current Meta Muse weekly and permanent quota (plan type, used/remaining percentage, weekly reset timestamp, and permanent remaining tokens), and overwrite the local file "C:\your\path\UsageWidget\muse-usage.json" with a single-line valid JSON object in this exact schema (no Markdown fences or extra commentary):
> {"plan":"free","usedPercent":24,"remainingPercent":76,"weeklyReset":"2026-12-30 01:41 HKT","weekly":{"usedPercent":24,"remainingPercent":76,"reset":"2026-12-30 01:41 HKT"},"permanent":{"usedPercent":0,"remainingPercent":100,"remainingTokens":4000000000}}
> If totalTokens is provided natively, include it as well. Include an explicit timezone abbreviation (e.g. HKT / UTC) in the reset timestamp.
> ```

<sub>* Note: If `totalTokens` / `limitTokens` is omitted and `remainingPercent > 0`, the widget estimates the total as `remainingTokens / (remainingPercent / 100)` (e.g., `4B / 4B`; integer percentages below 100% may introduce up to ~1% rounding error). `muse-usage.json` is listed in `.gitignore` so personal quota data is never committed.</sub>

---

## Build from Source

Requires Windows 10/11 and Visual Studio 2019 / 2022 with the "Desktop development with C++" workload.

```bat
build.bat
```

`build.bat` locates the MSVC toolchain automatically via `vswhere.exe` and produces `UsageWidget.exe`.

---

## Limitations & Notes

- Codex `wham/usage` and Claude `api/oauth/usage` are undocumented internal endpoints and may change without notice (Codex automatically falls back to local session logs and indicates the source).
- Claude integration only supports Pro / Max / Claude Code subscriptions, not standard pay-as-you-go Anthropic API keys (no public balance API is provided).
- The widget does not refresh expired OAuth `refresh_token`s; open the corresponding client or sign in again, then double-click to refresh.

---

## License

Licensed under the [MIT + NO CLAUDE License (MITNC-1.0)](LICENSE) (SPDX: `LicenseRef-MITNC-1.0`), a source-available license.
