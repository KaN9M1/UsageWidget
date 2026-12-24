# UsageWidget

[中文](README.md) | **English**

An ultra-lightweight native Win32 desktop widget for Windows to monitor AI coding/chat quotas and API balances in real time.

- **Single file, zero runtime dependencies**: Native C++ / Win32 + WinHTTP + WIC, compiled with static CRT (~**340 KB**).
- **Minimal resource footprint**: Enables Windows EcoQoS efficiency mode and disables IME injection in-process (preventing IME DLL bloat). Measured idle private working set is ~**2.3 MB** with near **0%** idle CPU.
- **Crisp rendering at any background opacity**: Uses `UpdateLayeredWindow` with dual-background alpha recovery compositing so text and progress bars stay 100% opaque and razor sharp while only the background becomes transparent.

---

## Features

- **Multiple data sources** (auto-refreshes every 5 minutes; double-click to refresh immediately):
  | Service | Data Source | Notes |
  | --- | --- | --- |
  | **Codex** | Live endpoint `chatgpt.com/backend-api/wham/usage` (falls back to `~/.codex/sessions` logs on failure) | Shows 5-hour & weekly remaining quotas and reset countdowns |
  | **Antigravity** | Official CLI `agy usage --json` | Shows `Gemini 5h / Weekly` and `Claude 5h / Weekly` |
  | **Meta Muse** | CLI `muse usage --json` (command configurable in ini) | Hidden by default; requires signed-in `muse` CLI |
  | **DeepSeek** | Official API `api.deepseek.com/user/balance` | Shows balance, bonus & top-up details (optional `Budget` for progress bar) |
  | **Claude** | OAuth endpoint `api.anthropic.com/api/oauth/usage` | For Claude Pro / Max / Claude Code subscriptions only |
- **Live right-click menu configuration**:
  - Toggle visibility of each provider (keeps at least 1 visible)
  - **Order**: Move up / Move down / Move to top / Move to bottom (persisted in `[General] Order=`)
  - **Light theme** / Dark theme switch
  - **Background image**: WIC-backed PNG / JPG / BMP / WebP with centered cover-crop scaling
  - **Background opacity**: `100%` / `85%` / `70%` / `50%` / `30%` / `15%` / `0%` (background only; foreground stays opaque)
  - **Language / 语言**: Chinese (default) / English instant UI switch without re-fetching
  - Always on top, Run at startup, Open config file, Open program folder
- Drag anywhere to move; remembers window position and handles per-monitor DPI scaling.

---

## Getting Started

1. Download `UsageWidget.exe` from [Releases](https://github.com/KaN9M1/UsageWidget/releases), place it in any folder, and run it (`UsageWidget.ini` is created automatically on first launch).
2. Configure the providers you want to monitor (double-click the widget to refresh after changes):
   - **Codex**: Automatically reads `%USERPROFILE%\.codex\auth.json` when Codex is signed in locally.
   - **Antigravity**: Install and sign in to Antigravity CLI (`agy` v1.5.22+).
   - **Meta Muse**: Install and sign in to `muse` CLI, or customize `[Muse] Command=` in `UsageWidget.ini`.
   - **DeepSeek**: Set `ApiKey=` under `[DeepSeek]` in `UsageWidget.ini`, or set the `DEEPSEEK_API_KEY` environment variable (recommended to avoid plaintext keys on disk).
   - **Claude**: Run `claude login` to generate `%USERPROFILE%\.claude\.credentials.json`, or set `[Claude] AccessToken=` / `CLAUDE_CODE_OAUTH_TOKEN`.

> **Privacy**: Credentials are only read locally and sent directly to each provider's official domain. Nothing is sent to third-party servers. `UsageWidget.ini` and `raw_*.txt` are excluded by `.gitignore`.

---

## Build from Source

Requires Windows 10/11 and Visual Studio 2019 / 2022 with the "Desktop development with C++" workload.

```bat
build.bat
```

`build.bat` locates the MSVC toolchain automatically via `vswhere.exe` and produces `UsageWidget.exe`.

---

## Limitations & Notes

- Codex `wham/usage` and Claude `api/oauth/usage` are undocumented internal endpoints and may change or break without notice (Codex automatically falls back to local session logs and indicates the source).
- Claude integration only supports Pro / Max / Claude Code subscriptions, not standard pay-as-you-go Anthropic API keys (no public balance API is provided).
- The widget does not refresh expired OAuth `refresh_token`s; open the corresponding client or sign in again, then double-click to refresh.

---

## License

Licensed under the [MIT + NO CLAUDE License (MITNC-1.0)](LICENSE) (SPDX: `LicenseRef-MITNC-1.0`), a source-available license.
