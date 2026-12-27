# Muse 对接中转站使用说明

本文档用于指导「Muse」从云端中转站拉取全部 AI 额度汇总，并整理成简洁的微信汇报文本发送给用户。

---

## 1. 基本信息与密钥存放规范

- **中转站地址**：`https://usage.nolovenowar.top`（如后续更换域名，以用户最新配置为准）
- **所需密钥**：Muse 只需 **读密钥（`RELAY_READ_KEY`）**，仅用于 `GET` 查询，无写入权限。
- **密钥存放位置（严禁写进代码、日志、聊天记录或 Git 仓库）**：
  - 推荐存入环境变量 `USAGE_RELAY_READ_KEY`，或单独的受保护本地文件（如 `~/.config/usage-relay/read.key`，权限 `chmod 600`），运行时读取；
  - 日志与回复消息中**严禁打印**密钥明文或 `Authorization` 请求头。
  - *(若后续启用 Muse 直接推送额度，再另行单独存放 `USAGE_RELAY_WRITE_KEY`，不要与读密钥混用。)*

---

## 2. 拉取全部额度汇总（核心接口）

### 接口与示例 `curl`

```bash
curl -fsS "https://usage.example.com/api/v1/summary" \
  -H "Authorization: Bearer ${USAGE_RELAY_READ_KEY}"
```

- 健康检查（无密钥，仅用于探活）：`GET https://usage.example.com/healthz` → `{"status":"ok"}`
- 单独查询某一来源：`GET https://usage.example.com/api/v1/usage/{source}`（如 `codex`、`antigravity`、`muse`、`deepseek`、`claude`）

### 返回示例

```json
{
  "generatedAt": "2026-12-27T06:43:58Z",
  "staleThresholdSeconds": 7200,
  "count": 3,
  "staleSources": [],
  "sources": {
    "antigravity": {
      "source": "antigravity",
      "receivedAt": "2026-12-27T06:43:58Z",
      "ageSeconds": 125,
      "stale": false,
      "staleThresholdSeconds": 7200,
      "data": {
        "schemaVersion": 1,
        "source": "antigravity",
        "updatedAt": "2026-12-27T06:43:58Z",
        "items": [
          {
            "id": "gemini-5h",
            "label": "Gemini 5小时",
            "labelEn": "Gemini 5h",
            "kind": "quota",
            "remainingPercent": 88.01,
            "usedPercent": 11.99,
            "resetAt": "2026-12-27T10:17:17Z"
          },
          {
            "id": "gemini-weekly",
            "label": "Gemini 每周",
            "labelEn": "Gemini Weekly",
            "kind": "quota",
            "remainingPercent": 89.22,
            "usedPercent": 10.78,
            "resetAt": "2026-12-31T03:43:30Z"
          }
        ]
      }
    },
    "codex": {
      "source": "codex",
      "receivedAt": "2026-12-27T06:43:58Z",
      "ageSeconds": 125,
      "stale": false,
      "staleThresholdSeconds": 7200,
      "data": {
        "schemaVersion": 1,
        "source": "codex",
        "plan": "plus",
        "updatedAt": "2026-12-27T06:43:58Z",
        "items": [
          {
            "id": "5h",
            "label": "5小时",
            "labelEn": "5h",
            "kind": "quota",
            "remainingPercent": 100.0,
            "usedPercent": 0.0,
            "resetAt": "2026-12-27T11:43:58Z"
          },
          {
            "id": "weekly",
            "label": "每周",
            "labelEn": "Weekly",
            "kind": "quota",
            "remainingPercent": 72.0,
            "usedPercent": 28.0,
            "resetAt": "2026-12-31T00:00:00Z"
          }
        ]
      }
    },
    "muse": {
      "source": "muse",
      "receivedAt": "2026-12-27T06:43:58Z",
      "ageSeconds": 125,
      "stale": false,
      "staleThresholdSeconds": 900,
      "data": {
        "schemaVersion": 1,
        "source": "muse",
        "plan": "free",
        "updatedAt": "2026-12-27T06:40:00Z",
        "items": [
          {
            "id": "weekly",
            "label": "每周",
            "labelEn": "Weekly",
            "kind": "quota",
            "remainingPercent": 24.0,
            "usedPercent": 76.0,
            "resetAt": "2026-12-30T01:41:00+08:00"
          },
          {
            "id": "permanent",
            "label": "永久",
            "labelEn": "Permanent",
            "kind": "tokens",
            "remainingPercent": 100.0,
            "usedPercent": 0.0,
            "remainingTokens": 4000000000
          }
        ]
      }
    }
  }
}
```

---

## 3. 数据过期（`stale`）与异常汇报规则

服务端会按来源自动计算 `ageSeconds`（距今秒数）和 `stale`（是否过期）：
- **Muse**：白天（北京时间 12:00–24:00）超过 **15 分钟（900 秒）**、夜里（00:00–12:00）超过 **100 分钟（6000 秒）** 判为 `stale: true`；
- **其他来源**（Codex / Antigravity / DeepSeek / Claude 等）：默认超过 **2 小时（7200 秒）** 判为 `stale: true`。

**Muse 汇报时必须遵守**：
1. **`stale: false`**：正常展示，并注明「更新于 X 分钟前」（将 `ageSeconds` 换算为分钟/小时）。
2. **`stale: true`**：必须在该来源后显式标注 **`⚠️ 已过期（X小时前，电脑可能已离线）`**，**严禁把旧快照当成当前实时额度**。
3. **重置时间换算**：将 `resetAt` 统一转换为北京时间（UTC+8）可读格式（如 `12-30 01:41` 或 `今日 19:44`）。
4. **余额类来源（`kind: "balance"`，如 DeepSeek）**：直接汇报币种与余额（如 `¥110.50`，附赠金/充值明细），不套百分比。
5. **接口异常 / 缺失来源**：若中转站不可达、返回 401/5xx、或 `sources` 为空，直接告知用户具体状态码或超时原因，不编造数据。

---

## 4. 微信汇报文本示例

### 示例 A：全部新鲜

```text
📊 AI 额度汇总（14:45）

• Codex (plus)｜更新于 2 分钟前
  - 5小时：剩 100%（重置 19:44）
  - 每周：剩 72%（重置 12-31 08:00）

• Antigravity｜更新于 2 分钟前
  - Gemini 5小时：剩 88%（重置 18:17）
  - Gemini 每周：剩 89%（重置 12-31 11:43）
  - Claude 5小时：剩 100%
  - Claude 每周：剩 71%（重置 12-31 12:11）

• Meta Muse (free)｜更新于 2 分钟前
  - 每周：剩 24%（重置 12-30 01:41）
  - 永久：剩 100%（4B tokens）
```

### 示例 B：PC 关机导致部分来源过期（`stale: true`）

```text
📊 AI 额度汇总（22:10）

• Codex (plus)｜⚠️ 已过期（更新于 4 小时前，PC 可能离线）
  - 5小时：剩 100%（可能已刷新）
  - 每周：剩 72%（重置 12-31 08:00）

• Antigravity｜⚠️ 已过期（更新于 4 小时前，PC 可能离线）
  - Gemini 每周：剩 89%（重置 12-31 11:43）
  - Claude 每周：剩 71%（重置 12-31 12:11）

• Meta Muse (free)｜更新于 3 分钟前
  - 每周：剩 24%（重置 12-30 01:41）
  - 永久：剩 100%（4B tokens）
```

---

## 5. （可选）Muse 直接推送自身额度

当前默认由本机 UsageWidget 统一上传所有已启用来源。如果日后希望 PC 关机时 Muse 也能独立更新云端 Muse 额度：
1. 在本机 `UsageWidget.ini` 的 `[Relay]` 中设置 `ExcludeSources=Muse`（避免覆盖）；
2. Muse 直接使用**原有 `muse-usage.json` 格式**（无需改字段）调用 `PUT /api/v1/usage/muse`：

```bash
curl -fsS -X PUT "https://usage.example.com/api/v1/usage/muse" \
  -H "Authorization: Bearer ${USAGE_RELAY_WRITE_KEY}" \
  -H "Content-Type: application/json" \
  --data-binary "@/path/to/muse-usage.json"
```

服务端会自动将原有 Muse 字段映射为统一 v1 格式：

| 原 `muse-usage.json` 字段 | 统一 v1 格式字段 | 说明 |
| :--- | :--- | :--- |
| `plan` | `data.plan` | 套餐名（如 `free`） |
| `weekly.remainingPercent` / `weekly.usedPercent` | `data.items[0].remainingPercent` / `usedPercent` | `id="weekly"`，缺一自动互补 |
| `weekly.reset` / `weeklyReset` | `data.items[0].resetAt` | 支持 ISO-8601 与 `"Dec 30 at 1:41 AM HKT"`，自动转 ISO-8601 |
| `permanent.remainingPercent` / `usedPercent` | `data.items[1].remainingPercent` / `usedPercent` | `id="permanent"`, `kind="tokens"` |
| `permanent.remainingTokens` / `totalTokens` | `data.items[1].remainingTokens` / `totalTokens` | 非负整数 |

> **安全红线**：推送内容仅允许上述额度与重置时间字段，**严禁**包含任何账号 Token、Cookie、邮箱、密码或 API Key（服务端也会直接 `400` 拦截）。
