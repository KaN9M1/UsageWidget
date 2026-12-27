#!/usr/bin/env bash
# UsageWidget Relay 一键部署 / 迁移恢复脚本 (Ubuntu / Debian)
# 自动适配 systemd (完整 VPS) 与 supervisor (容器/tini 环境，如 Altare 免费节点)
#
# 用法:
#   sudo bash deploy.sh
#   # 可选：通过环境变量传入 Cloudflare Tunnel Token（避免写进命令历史）
#   read -rs CF_TUNNEL_TOKEN && export CF_TUNNEL_TOKEN && sudo -E bash deploy.sh

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="/opt/usage-relay"
CONF_DIR="/etc/usage-relay"
DATA_DIR="/var/lib/usage-relay"
LOG_DIR="/var/log/usage-relay"
ENV_FILE="${CONF_DIR}/relay.env"
CF_ENV_FILE="${CONF_DIR}/cloudflared.env"

if [[ "$(id -u)" -ne 0 ]]; then
  echo "[Error] 请以 root 身份运行此脚本 (sudo bash deploy.sh)" >&2
  exit 1
fi

if [[ ! -f "${SCRIPT_DIR}/server.py" ]]; then
  echo "[Error] 未找到 ${SCRIPT_DIR}/server.py，请在 relay/ 目录内运行" >&2
  exit 1
fi

HAS_SYSTEMD=0
if [[ "$(ps -p 1 -o comm= 2>/dev/null || true)" == "systemd" ]] && [[ -d /run/systemd/system ]]; then
  HAS_SYSTEMD=1
fi

echo "==> [1/6] 检测环境: init=$(ps -p 1 -o comm= 2>/dev/null || echo unknown), systemd=${HAS_SYSTEMD}"

echo "==> [2/6] 安装基础依赖 (python3, curl, ca-certificates${HAS_SYSTEMD:+, supervisor(按需)})"
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
PKGS=(python3 curl ca-certificates)
if [[ "${HAS_SYSTEMD}" -eq 0 ]]; then
  PKGS+=(supervisor)
fi
apt-get install -y --no-install-recommends "${PKGS[@]}" >/dev/null

echo "==> [3/6] 部署程序与目录权限"
install -d -m 755 "${APP_DIR}"
install -d -m 700 "${CONF_DIR}"
install -d -m 700 "${DATA_DIR}"
install -d -m 750 "${LOG_DIR}"
install -m 755 "${SCRIPT_DIR}/server.py" "${APP_DIR}/server.py"

cat > "${APP_DIR}/run-cloudflared.sh" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
if [[ ! -f /etc/usage-relay/cloudflared.env ]]; then
  echo "[usage-relay-cloudflared] missing /etc/usage-relay/cloudflared.env" >&2
  exit 1
fi
set -a
# shellcheck disable=SC1091
source /etc/usage-relay/cloudflared.env
set +a
if [[ -z "${TUNNEL_TOKEN:-}" ]]; then
  echo "[usage-relay-cloudflared] TUNNEL_TOKEN is empty" >&2
  exit 1
fi
exec /usr/local/bin/cloudflared tunnel --no-autoupdate run
EOF
chmod 755 "${APP_DIR}/run-cloudflared.sh"

echo "==> [4/6] 初始化密钥与环境文件 (${ENV_FILE})"
GENERATED_NEW_KEYS=0
if [[ ! -f "${ENV_FILE}" ]]; then
  READ_KEY="$(python3 -c 'import secrets; print(secrets.token_urlsafe(32))')"
  WRITE_KEY="$(python3 -c 'import secrets; print(secrets.token_urlsafe(32))')"
  umask 077
  cat > "${ENV_FILE}" <<EOF
RELAY_BIND=127.0.0.1
RELAY_PORT=8787
RELAY_DATA_DIR=${DATA_DIR}
RELAY_LOG_FILE=${LOG_DIR}/relay.log
RELAY_READ_KEY=${READ_KEY}
RELAY_WRITE_KEY=${WRITE_KEY}
RELAY_STALE_SECONDS=7200
RELAY_TZ_OFFSET_HOURS=8
RELAY_SOURCE_STALE_RULES=muse:day=12-24:900,night=6000
RELAY_HISTORY_LIMIT=50
RELAY_MAX_BODY_BYTES=65536
RELAY_READ_RPM=60
RELAY_WRITE_RPM=30
RELAY_TRUST_PROXY_LOOPBACK=1
EOF
  chmod 600 "${ENV_FILE}"
  GENERATED_NEW_KEYS=1
else
  chmod 600 "${ENV_FILE}"
  echo "    已保留现有 ${ENV_FILE}（不覆盖已有密钥）"
fi

echo "==> [5/6] 配置 Cloudflare Tunnel (cloudflared)"
ENABLE_CF=0
if [[ -n "${CF_TUNNEL_TOKEN:-}" ]]; then
  umask 077
  printf 'TUNNEL_TOKEN=%s\n' "${CF_TUNNEL_TOKEN}" > "${CF_ENV_FILE}"
  chmod 600 "${CF_ENV_FILE}"
  ENABLE_CF=1
elif [[ -f "${CF_ENV_FILE}" ]]; then
  chmod 600 "${CF_ENV_FILE}"
  ENABLE_CF=1
elif [[ -t 0 ]]; then
  echo "    如果你已在 Cloudflare Zero Trust 创建好 Tunnel，可直接粘贴 Token（输入不会回显，直接回车可跳过稍后再配）："
  printf "    CF_TUNNEL_TOKEN: "
  read -rs INPUT_TOKEN || true
  echo ""
  if [[ -n "${INPUT_TOKEN:-}" ]]; then
    umask 077
    printf 'TUNNEL_TOKEN=%s\n' "${INPUT_TOKEN}" > "${CF_ENV_FILE}"
    chmod 600 "${CF_ENV_FILE}"
    ENABLE_CF=1
  else
    echo "    已跳过 cloudflared 配置（后续可随时将 TUNNEL_TOKEN=... 写入 ${CF_ENV_FILE} 并重跑 deploy.sh）"
  fi
fi

if [[ "${ENABLE_CF}" -eq 1 ]]; then
  if [[ ! -x /usr/local/bin/cloudflared ]]; then
    ARCH="$(dpkg --print-architecture)"
    case "${ARCH}" in
      amd64|arm64|armhf|386) CF_ARCH="${ARCH}" ;;
      *) echo "[Error] 不支持的架构: ${ARCH}" >&2; exit 1 ;;
    esac
    CF_URL="https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-${CF_ARCH}"
    echo "    下载 cloudflared (${CF_ARCH})..."
    curl -fsSL "${CF_URL}" -o /usr/local/bin/cloudflared.tmp
    chmod 755 /usr/local/bin/cloudflared.tmp
    mv -f /usr/local/bin/cloudflared.tmp /usr/local/bin/cloudflared
  fi
fi

echo "==> [6/6] 注册并启动托管服务"
if [[ "${HAS_SYSTEMD}" -eq 1 ]]; then
  install -m 644 "${SCRIPT_DIR}/usage-relay.service" /etc/systemd/system/usage-relay.service
  systemctl daemon-reload
  systemctl enable --now usage-relay.service
  systemctl restart usage-relay.service

  if [[ "${ENABLE_CF}" -eq 1 ]]; then
    install -m 644 "${SCRIPT_DIR}/usage-relay-cloudflared.service" /etc/systemd/system/usage-relay-cloudflared.service
    systemctl daemon-reload
    systemctl enable --now usage-relay-cloudflared.service
    systemctl restart usage-relay-cloudflared.service
  fi
else
  cat > /etc/supervisor/conf.d/usage-relay.conf <<EOF
[program:usage-relay]
command=/usr/bin/python3 ${APP_DIR}/server.py
environment=RELAY_ENV_FILE="${ENV_FILE}"
directory=${APP_DIR}
autostart=true
autorestart=true
startsecs=2
stopasgroup=true
killasgroup=true
stdout_logfile=${LOG_DIR}/supervisor-relay.out.log
stdout_logfile_maxbytes=2MB
stdout_logfile_backups=3
stderr_logfile=${LOG_DIR}/supervisor-relay.err.log
stderr_logfile_maxbytes=2MB
stderr_logfile_backups=3
EOF

  if [[ "${ENABLE_CF}" -eq 1 ]]; then
    cat > /etc/supervisor/conf.d/usage-relay-cloudflared.conf <<EOF
[program:usage-relay-cloudflared]
command=${APP_DIR}/run-cloudflared.sh
directory=${APP_DIR}
autostart=true
autorestart=true
startsecs=3
stopasgroup=true
killasgroup=true
stdout_logfile=${LOG_DIR}/cloudflared.out.log
stdout_logfile_maxbytes=2MB
stdout_logfile_backups=3
stderr_logfile=${LOG_DIR}/cloudflared.err.log
stderr_logfile_maxbytes=2MB
stderr_logfile_backups=3
EOF
  fi

  if ! supervisorctl status >/dev/null 2>&1; then
    supervisord -c /etc/supervisor/supervisord.conf
    sleep 1
  fi
  supervisorctl reread >/dev/null
  supervisorctl update >/dev/null
  supervisorctl restart usage-relay >/dev/null
  if [[ "${ENABLE_CF}" -eq 1 ]]; then
    supervisorctl restart usage-relay-cloudflared >/dev/null || true
  fi
fi

# 安装统一管理命令 usage-relay-ctl
cat > /usr/local/bin/usage-relay-ctl <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
CMD="${1:-status}"
HAS_SYSTEMD=0
if [[ "$(ps -p 1 -o comm= 2>/dev/null || true)" == "systemd" ]] && [[ -d /run/systemd/system ]]; then
  HAS_SYSTEMD=1
fi
case "${CMD}" in
  start)
    if [[ "${HAS_SYSTEMD}" -eq 1 ]]; then
      systemctl start usage-relay
      [[ -f /etc/systemd/system/usage-relay-cloudflared.service ]] && systemctl start usage-relay-cloudflared || true
    else
      supervisorctl status >/dev/null 2>&1 || supervisord -c /etc/supervisor/supervisord.conf
      supervisorctl start usage-relay || true
      [[ -f /etc/supervisor/conf.d/usage-relay-cloudflared.conf ]] && supervisorctl start usage-relay-cloudflared || true
    fi
    ;;
  stop)
    if [[ "${HAS_SYSTEMD}" -eq 1 ]]; then
      systemctl stop usage-relay || true
      [[ -f /etc/systemd/system/usage-relay-cloudflared.service ]] && systemctl stop usage-relay-cloudflared || true
    else
      supervisorctl stop usage-relay || true
      [[ -f /etc/supervisor/conf.d/usage-relay-cloudflared.conf ]] && supervisorctl stop usage-relay-cloudflared || true
    fi
    ;;
  restart)
    if [[ "${HAS_SYSTEMD}" -eq 1 ]]; then
      systemctl restart usage-relay
      [[ -f /etc/systemd/system/usage-relay-cloudflared.service ]] && systemctl restart usage-relay-cloudflared || true
    else
      supervisorctl status >/dev/null 2>&1 || supervisord -c /etc/supervisor/supervisord.conf
      supervisorctl restart usage-relay
      [[ -f /etc/supervisor/conf.d/usage-relay-cloudflared.conf ]] && supervisorctl restart usage-relay-cloudflared || true
    fi
    ;;
  status)
    if [[ "${HAS_SYSTEMD}" -eq 1 ]]; then
      systemctl --no-pager status usage-relay usage-relay-cloudflared 2>/dev/null || systemctl --no-pager status usage-relay
    else
      supervisorctl status
    fi
    ;;
  logs)
    tail -n 50 /var/log/usage-relay/relay.log 2>/dev/null || echo "(no logs yet)"
    ;;
  health)
    curl -fsS http://127.0.0.1:8787/healthz && echo ""
    ;;
  *)
    echo "Usage: usage-relay-ctl {start|stop|restart|status|logs|health}" >&2
    exit 2
    ;;
esac
EOF
chmod 755 /usr/local/bin/usage-relay-ctl

# 健康检查（最多重试 10 次，每次间隔 0.5s）
HEALTH_OK=0
for _ in $(seq 1 10); do
  if curl -fsS http://127.0.0.1:8787/healthz >/dev/null 2>&1; then
    HEALTH_OK=1
    break
  fi
  sleep 0.5
done
if [[ "${HEALTH_OK}" -eq 1 ]]; then
  echo ""
  echo "=== 部署成功！本地健康检查通过: http://127.0.0.1:8787/healthz ==="
else
  echo "[Error] 本地健康检查失败，请执行 usage-relay-ctl status 与 usage-relay-ctl logs 排查" >&2
  exit 1
fi

if [[ "${GENERATED_NEW_KEYS}" -eq 1 ]]; then
  echo ""
  echo "======================================================================"
  echo "  首次部署已生成随机密钥（仅此打印一次，请立即保存到密码管理器）："
  echo "  RELAY_READ_KEY  = ${READ_KEY}"
  echo "  RELAY_WRITE_KEY = ${WRITE_KEY}"
  echo "  服务器存放路径  = ${ENV_FILE} (权限 600)"
  echo "======================================================================"
fi

if [[ "${HAS_SYSTEMD}" -eq 0 ]]; then
  echo ""
  echo "[提示] 当前为容器/tini 环境（无 systemd），已使用 supervisor 托管崩溃自动重启。"
  echo "       若从面板重启容器后发现服务未自动拉起，请登录执行: usage-relay-ctl start"
  echo "       （若 Altare 面板支持自定义启动命令，可配置开机执行 supervisord -c /etc/supervisor/supervisord.conf）"
fi
