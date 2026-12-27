# UsageWidget Cloud Relay（AI 额度信息中转站）

轻量、零第三方依赖（Python 3 标准库）的 AI 额度中转服务，用于接收本机 [UsageWidget](../UsageWidget.cpp) 后台上传的各平台额度快照，并对外通过受鉴权的 HTTPS 接口提供按来源查询与全量汇总（供 Muse / 微信机器人等按需读取）。

---

## 1. 接口一览

| 方法与路径 | 鉴权 | 说明 |
| :--- | :--- | :--- |
| `GET /healthz` | 无 | 健康检查，仅返回 `{"status":"ok"}`，不泄露任何数据 |
| `PUT /api/v1/usage/{source}` | `Bearer RELAY_WRITE_KEY` | 写入/更新某来源最新额度（原子落盘 + 保留最近 50 份历史） |
| `GET /api/v1/usage/{source}` | `Bearer RELAY_READ_KEY` | 读取某来源最新额度，附带 `receivedAt`、`ageSeconds`、`stale`、`staleThresholdSeconds` |
| `GET /api/v1/summary` | `Bearer RELAY_READ_KEY` | 一次返回全部来源最新额度与过期状态 |

- `{source}` 严格限制为 `^[a-z0-9][a-z0-9-]{0,31}$`（如 `codex`、`antigravity`、`muse`、`deepseek`、`claude`，可扩展新名称，杜绝路径穿越）。

---

## 2. 统一额度 JSON 格式（Schema v1）

所有来源共用一套非敏感额度字段：

```json
{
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
    }
  ]
}
```

- 余额类来源（`deepseek`）：`kind="balance"`，包含 `currency`、`balance`、`grantedBalance`、`toppedUpBalance`、`available`、`subText`、`subTextEn`。
- Token 池类来源（`muse` 永久额度）：`kind="tokens"`，附加 `remainingTokens`、`totalTokens`。
- 向后兼容：向 `PUT /api/v1/usage/muse` 直接提交原有 `muse-usage.json`（含 `weekly` / `permanent` / `weeklyReset` 及 `"Dec 30 at 1:41 AM HKT"` 英文日期）时，服务端自动校验并标准化为上述 v1 格式。

---

## 3. 安全设计

- **读写密钥分离**：`RELAY_READ_KEY` 与 `RELAY_WRITE_KEY` 各自独立（32 字节 URL-safe 随机串），使用 `hmac.compare_digest` 恒定时间比对；`UsageWidget.ini` 仅需 `WriteKey`，Muse 查询汇总仅需 `ReadKey`。
- **密钥不入库**：密钥仅存于服务器 `/etc/usage-relay/relay.env`（权限 `600`），仓库只保留 [.env.example](.env.example)。
- **输入白名单与敏感内容拦截**：请求体上限 `64 KiB`、强制 `application/json`、严格字段白名单拒绝未知键，并对字符串值拦截常见密钥/JWT/Cookie/邮箱模式。
- **限流与日志脱敏**：默认每 IP 读 60 次/分、写 30 次/分（仅当来自 `127.0.0.1/::1` 时信任反代头 `CF-Connecting-IP` / `X-Forwarded-For`）；日志轮转且不记录 `Authorization` 头或密钥。
- **原子写入**：先写同目录临时文件并 `fsync`，再 `os.replace` 替换，并按来源保留最近 50 份历史快照。

---

## 4. 一键部署与服务器迁移

### 4.1 有公网 80/443 的 VPS（推荐：Caddy 自动 HTTPS）

1. 在 DNS（如 Cloudflare）添加 `A` 记录：`usage.<你的域名>` → `<服务器公网 IP>`（建议先灰云仅 DNS，放行安全组 `80/tcp` 与 `443/tcp`；中转服务仅监听 `127.0.0.1:8787`，勿对外开放 8787）。
2. 登录服务器执行：
   ```bash
   sudo git clone --depth 1 https://github.com/KaN9M1/UsageWidget.git /opt/UsageWidget-repo
   cd /opt/UsageWidget-repo/relay
   sudo RELAY_DOMAIN=usage.<你的域名> bash deploy.sh
   ```
3. 首次运行会自动生成并仅打印一次 `RELAY_READ_KEY` 与 `RELAY_WRITE_KEY`，立即保存。
4. 若服务器已有 Nginx/Apache 占用 80/443，脚本会自动跳过 Caddy 并打印反代配置片段，不会影响现有站点；若旧 Debian/Ubuntu 的 `apt` 源失效，脚本会自动降级下载 Caddy 官方单文件静态二进制。

### 4.2 无公网端口 / NAT 容器节点（备选：Cloudflare Tunnel）

1. 在 Cloudflare Zero Trust 创建 Tunnel，将公网主机名指向 `http://127.0.0.1:8787`，复制纯 `eyJ...` Token。
2. 在服务器执行 `sudo bash deploy.sh`，选择模式 `2`（Cloudflare Tunnel）并静默粘贴 Token。
3. 脚本自动适配 `systemd`（完整 VPS）或 `supervisor`（无 systemd 容器）。

### 4.3 迁移到新服务器（如切换新加坡节点）

额度数据会由插件自动重新推送，**无需迁移旧数据**：
1. 在新服务器上重新执行上方一键部署命令（拿到新密钥，或把旧 `/etc/usage-relay/relay.env` 提前放好以复用原密钥）；
2. **Caddy 模式**：把 DNS 的 `A` 记录指向新服务器 IP 即可；
3. **Cloudflare Tunnel 模式**：新机器填入同一个 Tunnel Token，停掉旧机器即可，域名与客户端均零改动。

---

## 5. 本机 UsageWidget 配置

在 [UsageWidget.ini](../UsageWidget.ini) 末尾添加：

```ini
[Relay]
Url=https://usage.<你的域名>
WriteKey=<你的 RELAY_WRITE_KEY>
UploadEnabled=1
UploadIntervalMinutes=5
ExcludeSources=
```

保存后双击桌面小部件刷新即可开始后台静默上传（失败自动按 `1→2→4→8→16→30 分钟` 指数退避，不弹窗、不影响原有显示）。

---

## 6. 常用运维与密钥轮换

```bash
# 查看服务状态 / 本地健康检查 / 最近日志 / 重启
sudo usage-relay-ctl status
sudo usage-relay-ctl health
sudo usage-relay-ctl logs
sudo usage-relay-ctl restart

# 调整 stale 过期规则或阈值后重启生效
sudo nano /etc/usage-relay/relay.env
sudo usage-relay-ctl restart

# 更新代码（保留现有密钥与数据）
cd /opt/UsageWidget-repo && sudo git pull
cd relay && sudo RELAY_DOMAIN=usage.<你的域名> bash deploy.sh

# 一键轮换读写双密钥（保留历史数据）
sudo rm -f /etc/usage-relay/relay.env
cd /opt/UsageWidget-repo/relay && sudo RELAY_DOMAIN=usage.<你的域名> bash deploy.sh
```

Muse 拉取汇总与微信汇报说明见 [MUSE_INTEGRATION.md](MUSE_INTEGRATION.md)。
