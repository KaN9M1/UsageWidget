#!/usr/bin/env bash
# UsageWidget Relay 一键部署 / 迁移恢复脚本 (Linux: Ubuntu/Debian 优先)
# 支持两种 HTTPS 入口模式：
#   1) 公网 80/443 + Caddy 自动 HTTPS（推荐：有公网 IP 的 VPS）
#      用法: sudo RELAY_DOMAIN=usage.example.com bash deploy.sh
#   2) Cloudflare Tunnel（无公网端口 / NAT 节点）
#      用法: read -rs CF_TUNNEL_TOKEN && export CF_TUNNEL_TOKEN && sudo -E bash deploy.sh
#   3) 仅部署本地服务（127.0.0.1:8787，自行用现有 Nginx/Caddy 反代）
#      用法: sudo RELAY_HTTPS_MODE=none bash deploy.sh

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

PKG_MGR="none"
if command -v apt-get >/dev/null 2>&1; then
  PKG_MGR="apt"
elif command -v dnf >/dev/null 2>&1; then
  PKG_MGR="dnf"
elif command -v yum >/dev/null 2>&1; then
  PKG_MGR="yum"
fi

echo "==> [1/6] 检测环境: init=$(ps -p 1 -o comm= 2>/dev/null || echo unknown), systemd=${HAS_SYSTEMD}, pkg=${PKG_MGR}"

echo "==> [2/6] 检查基础依赖 (python3, curl)"
NEED_PKGS=()
command -v python3 >/dev/null 2>&1 || NEED_PKGS+=(python3)
command -v curl >/dev/null 2>&1 || NEED_PKGS+=(curl)
if [[ "${HAS_SYSTEMD}" -eq 0 ]] && ! command -v supervisord >/dev/null 2>&1; then
  NEED_PKGS+=(supervisor)
fi

if [[ "${#NEED_PKGS[@]}" -gt 0 ]]; then
  case "${PKG_MGR}" in
    apt)
      export DEBIAN_FRONTEND=noninteractive
      apt-get update -qq
      apt-get install -y --no-install-recommends "${NEED_PKGS[@]}" ca-certificates >/dev/null
      ;;
    dnf|yum)
      "${PKG_MGR}" install -y "${NEED_PKGS[@]}" ca-certificates >/dev/null
      ;;
    *)
      echo "[Error] 缺少依赖 (${NEED_PKGS[*]}) 且未识别包管理器，请手动安装后重试" >&2
      exit 1
      ;;
  esac
fi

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

echo "==> [5/6] 配置 HTTPS 入口"
HTTPS_MODE="${RELAY_HTTPS_MODE:-}"
DOMAIN="${RELAY_DOMAIN:-}"
ENABLE_CF=0
ENABLE_CADDY=0

if [[ -z "${HTTPS_MODE}" ]]; then
  if [[ -n "${DOMAIN}" ]]; then
    HTTPS_MODE="caddy"
  elif [[ -n "${CF_TUNNEL_TOKEN:-}" || -f "${CF_ENV_FILE}" ]]; then
    HTTPS_MODE="tunnel"
  elif [[ -t 0 ]]; then
    echo "    请选择 HTTPS 入口方式："
    echo "      1) Caddy 自动 HTTPS（推荐：有公网 80/443 端口且域名 A 记录指向本机）"
    echo "      2) Cloudflare Tunnel（无公网 80/443 时使用）"
    echo "      3) 跳过（仅启动 127.0.0.1:8787，自行用现有 Nginx/Caddy 反代）"
    printf "    输入选项 [1/2/3] (默认 1): "
    read -r CHOICE || true
    case "${CHOICE:-1}" in
      1)
        HTTPS_MODE="caddy"
        printf "    请输入绑定的完整域名（例如 usage.nolovenowar.top）: "
        read -r DOMAIN || true
        ;;
      2)
        HTTPS_MODE="tunnel"
        ;;
      *)
        HTTPS_MODE="none"
        ;;
    esac
  else
    HTTPS_MODE="none"
  fi
fi

if [[ "${HTTPS_MODE}" == "caddy" ]]; then
  if [[ -z "${DOMAIN}" ]]; then
    echo "[Error] 选择 Caddy 模式时必须提供域名 (RELAY_DOMAIN=usage.example.com)" >&2
    exit 1
  fi
  # 检查 80/443 是否已被非 Caddy 进程占用（如 Nginx/Apache）
  PORT_CONFLICT=""
  if command -v ss >/dev/null 2>&1; then
    OCC="$(ss -tlnp '( sport = :80 or sport = :443 )' 2>/dev/null | grep -v '^State' | grep -v 'caddy' || true)"
    if [[ -n "${OCC}" ]]; then
      PORT_CONFLICT="${OCC}"
    fi
  fi

  if [[ -n "${PORT_CONFLICT}" ]]; then
    echo "    [注意] 检测到本机 80/443 已被其他 Web 服务占用："
    echo "${PORT_CONFLICT}"
    echo "    为避免影响现有站点，已跳过自动安装 Caddy。请在你的现有 Nginx/反代中增加如下转发："
    echo "      server_name ${DOMAIN};"
    echo "      location / { proxy_pass http://127.0.0.1:8787; proxy_set_header X-Forwarded-For \$remote_addr; }"
  else
    if ! command -v caddy >/dev/null 2>&1; then
      echo "    安装 Caddy..."
      CADDY_APT_OK=0
      case "${PKG_MGR}" in
        apt)
          export DEBIAN_FRONTEND=noninteractive
          if apt-get update -qq 2>/dev/null && apt-get install -y --no-install-recommends caddy >/dev/null 2>&1; then
            CADDY_APT_OK=1
          fi
          ;;
        dnf|yum)
          if "${PKG_MGR}" install -y caddy >/dev/null 2>&1; then
            CADDY_APT_OK=1
          fi
          ;;
      esac

      if [[ "${CADDY_APT_OK}" -eq 0 ]]; then
        ARCH="$(uname -m)"
        case "${ARCH}" in
          x86_64|amd64) CADDY_ARCH="amd64" ;;
          aarch64|arm64) CADDY_ARCH="arm64" ;;
          armv7l|armhf) CADDY_ARCH="arm" ;;
          *) echo "[Error] 不支持的架构: ${ARCH}" >&2; exit 1 ;;
        esac
        echo "    apt/包源不可用，改用 Caddy 官方静态二进制 (${CADDY_ARCH})..."
        curl -fsSL "https://caddyserver.com/api/download?os=linux&arch=${CADDY_ARCH}" -o /usr/local/bin/caddy.tmp
        chmod 755 /usr/local/bin/caddy.tmp
        mv -f /usr/local/bin/caddy.tmp /usr/local/bin/caddy
      fi
    fi

    CADDY_BIN="$(command -v caddy)"
    install -d -m 755 /etc/caddy /etc/caddy/conf.d /var/lib/caddy
    if [[ "${HAS_SYSTEMD}" -eq 1 ]] && ! systemctl list-unit-files 2>/dev/null | grep -q '^caddy\.service'; then
      cat > /etc/systemd/system/caddy.service <<EOF
[Unit]
Description=Caddy Web Server
After=network-online.target
Wants=network-online.target

[Service]
Type=notify
Environment=XDG_DATA_HOME=/var/lib/caddy
Environment=XDG_CONFIG_HOME=/etc/caddy
ExecStart=${CADDY_BIN} run --environ --config /etc/caddy/Caddyfile --adapter caddyfile
ExecReload=${CADDY_BIN} reload --config /etc/caddy/Caddyfile --adapter caddyfile --force
TimeoutStopSec=5s
LimitNOFILE=1048576
AmbientCapabilities=CAP_NET_BIND_SERVICE
Restart=on-failure
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF
      systemctl daemon-reload
    fi

    cat > /etc/caddy/conf.d/usage-relay.caddy <<EOF
${DOMAIN} {
    encode zstd gzip
    reverse_proxy 127.0.0.1:8787 {
        header_up X-Forwarded-For {remote_host}
    }
}
EOF
    if [[ ! -f /etc/caddy/Caddyfile ]]; then
      printf 'import /etc/caddy/conf.d/*.caddy\n' > /etc/caddy/Caddyfile
    elif ! grep -q '/etc/caddy/conf.d/\*\.caddy' /etc/caddy/Caddyfile; then
      # 备份默认 Caddyfile；若是系统默认占位配置则直接替换，否则在末尾追加 import
      cp -a /etc/caddy/Caddyfile /etc/caddy/Caddyfile.bak
      if grep -q 'The Caddyfile is an easy way to configure' /etc/caddy/Caddyfile; then
        printf 'import /etc/caddy/conf.d/*.caddy\n' > /etc/caddy/Caddyfile
      else
        printf '\nimport /etc/caddy/conf.d/*.caddy\n' >> /etc/caddy/Caddyfile
      fi
    fi

    "${CADDY_BIN}" validate --config /etc/caddy/Caddyfile --adapter caddyfile >/dev/null
    ENABLE_CADDY=1
    echo "    已生成 Caddy 配置: /etc/caddy/conf.d/usage-relay.caddy (${DOMAIN} -> 127.0.0.1:8787)"
  fi
elif [[ "${HTTPS_MODE}" == "tunnel" ]]; then
  if [[ -n "${CF_TUNNEL_TOKEN:-}" ]]; then
    umask 077
    printf 'TUNNEL_TOKEN=%s\n' "${CF_TUNNEL_TOKEN}" > "${CF_ENV_FILE}"
    chmod 600 "${CF_ENV_FILE}"
    ENABLE_CF=1
  elif [[ -f "${CF_ENV_FILE}" ]]; then
    chmod 600 "${CF_ENV_FILE}"
    ENABLE_CF=1
  elif [[ -t 0 ]]; then
    echo "    请输入 Cloudflare Tunnel Token（输入不会回显，直接回车可跳过）："
    printf "    CF_TUNNEL_TOKEN: "
    read -rs INPUT_TOKEN || true
    echo ""
    if [[ -n "${INPUT_TOKEN:-}" ]]; then
      umask 077
      printf 'TUNNEL_TOKEN=%s\n' "${INPUT_TOKEN}" > "${CF_ENV_FILE}"
      chmod 600 "${CF_ENV_FILE}"
      ENABLE_CF=1
    fi
  fi

  if [[ "${ENABLE_CF}" -eq 1 && ! -x /usr/local/bin/cloudflared ]]; then
    ARCH="$(uname -m)"
    case "${ARCH}" in
      x86_64|amd64) CF_ARCH="amd64" ;;
      aarch64|arm64) CF_ARCH="arm64" ;;
      armv7l|armhf) CF_ARCH="armhf" ;;
      i386|i686) CF_ARCH="386" ;;
      *) echo "[Error] 不支持的架构: ${ARCH}" >&2; exit 1 ;;
    esac
    CF_URL="https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-${CF_ARCH}"
    echo "    下载 cloudflared (${CF_ARCH})..."
    curl -fsSL "${CF_URL}" -o /usr/local/bin/cloudflared.tmp
    chmod 755 /usr/local/bin/cloudflared.tmp
    mv -f /usr/local/bin/cloudflared.tmp /usr/local/bin/cloudflared
  fi
else
  echo "    已跳过自动 HTTPS 配置（仅监听 127.0.0.1:8787）"
fi

echo "==> [6/6] 注册并启动托管服务"
if [[ "${HAS_SYSTEMD}" -eq 1 ]]; then
  install -m 644 "${SCRIPT_DIR}/usage-relay.service" /etc/systemd/system/usage-relay.service
  systemctl daemon-reload
  systemctl enable --now usage-relay.service
  systemctl restart usage-relay.service

  if [[ "${ENABLE_CADDY}" -eq 1 ]]; then
    systemctl enable --now caddy.service
    systemctl reload caddy.service || systemctl restart caddy.service
  fi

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

  if [[ "${ENABLE_CADDY}" -eq 1 ]]; then
    cat > /etc/supervisor/conf.d/usage-relay-caddy.conf <<EOF
[program:usage-relay-caddy]
command=${CADDY_BIN} run --config /etc/caddy/Caddyfile --adapter caddyfile
autostart=true
autorestart=true
startsecs=3
stopasgroup=true
killasgroup=true
stdout_logfile=${LOG_DIR}/caddy.out.log
stdout_logfile_maxbytes=2MB
stdout_logfile_backups=3
stderr_logfile=${LOG_DIR}/caddy.err.log
stderr_logfile_maxbytes=2MB
stderr_logfile_backups=3
EOF
  fi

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
  if [[ "${ENABLE_CADDY}" -eq 1 ]]; then
    supervisorctl restart usage-relay-caddy >/dev/null || true
  fi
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
      [[ -f /etc/caddy/conf.d/usage-relay.caddy ]] && systemctl start caddy || true
      [[ -f /etc/systemd/system/usage-relay-cloudflared.service ]] && systemctl start usage-relay-cloudflared || true
    else
      supervisorctl status >/dev/null 2>&1 || supervisord -c /etc/supervisor/supervisord.conf
      supervisorctl start usage-relay || true
      [[ -f /etc/supervisor/conf.d/usage-relay-caddy.conf ]] && supervisorctl start usage-relay-caddy || true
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
      [[ -f /etc/caddy/conf.d/usage-relay.caddy ]] && systemctl reload caddy || true
      [[ -f /etc/systemd/system/usage-relay-cloudflared.service ]] && systemctl restart usage-relay-cloudflared || true
    else
      supervisorctl status >/dev/null 2>&1 || supervisord -c /etc/supervisor/supervisord.conf
      supervisorctl restart usage-relay
      [[ -f /etc/supervisor/conf.d/usage-relay-caddy.conf ]] && supervisorctl restart usage-relay-caddy || true
      [[ -f /etc/supervisor/conf.d/usage-relay-cloudflared.conf ]] && supervisorctl restart usage-relay-cloudflared || true
    fi
    ;;
  status)
    if [[ "${HAS_SYSTEMD}" -eq 1 ]]; then
      SVCS=(usage-relay)
      [[ -f /etc/caddy/conf.d/usage-relay.caddy ]] && SVCS+=(caddy)
      [[ -f /etc/systemd/system/usage-relay-cloudflared.service ]] && SVCS+=(usage-relay-cloudflared)
      systemctl --no-pager status "${SVCS[@]}"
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

if [[ "${ENABLE_CADDY}" -eq 1 ]]; then
  echo ""
  echo "[HTTPS] Caddy 已配置 ${DOMAIN} 自动申请/续期 HTTPS 证书。"
  echo "        请确保：1) DNS A 记录 ${DOMAIN} 已指向本机公网 IP；2) 防火墙/安全组已放行 80/tcp 和 443/tcp。"
fi

if [[ "${HAS_SYSTEMD}" -eq 0 ]]; then
  echo ""
  echo "[提示] 当前为非 systemd 容器环境，已使用 supervisor 托管崩溃自动重启。"
fi
