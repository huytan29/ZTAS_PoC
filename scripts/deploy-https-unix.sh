#!/usr/bin/env sh
set -eu

# One-command HTTPS deployment for a macOS or Linux host running ZTAS.
# Usage: sh scripts/deploy-https-unix.sh [server-ip]

server_ip=${1:-}
platform=$(uname -s)
hostname="ztas.ptit"
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

if [ -z "$server_ip" ]; then
  if [ "$platform" = Darwin ]; then
    default_interface=$(/sbin/route -n get default 2>/dev/null | awk '/interface:/{print $2; exit}')
    if [ -n "$default_interface" ]; then
      server_ip=$(ipconfig getifaddr "$default_interface" 2>/dev/null || true)
    fi
  elif [ "$platform" = Linux ]; then
    server_ip=$(ip -4 route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="src") {print $(i+1); exit}}' || true)
  fi
  if [ -z "$server_ip" ]; then
    echo '[ERROR] Khong tu xac dinh duoc IPv4. Chay lai: make deploy-https ZTAS_SERVER_IP=<IPv4>' >&2
    exit 1
  fi
  echo "[INFO] IPv4 mang cua server: $server_ip"
fi

if ! printf '%s' "$server_ip" | awk -F. '
  NF != 4 { valid = 0; exit }
  {
    valid = 1
    for (i = 1; i <= 4; i++) {
      if ($i !~ /^[0-9]+$/ || $i > 255) valid = 0
    }
  }
  END { exit(valid ? 0 : 1) }
'; then
  echo "[ERROR] '$server_ip' khong phai IPv4 hop le." >&2
  exit 1
fi

if ! command -v caddy >/dev/null 2>&1; then
  if [ "$platform" = Darwin ] && command -v brew >/dev/null 2>&1; then
    echo "[INFO] Dang cai Caddy qua Homebrew..."
    brew install caddy
  else
    echo "[ERROR] Can cai Caddy truoc khi trien khai." >&2
    exit 1
  fi
fi
if [ "$platform" = Linux ] && ! command -v update-ca-certificates >/dev/null 2>&1; then
  echo "[ERROR] Can update-ca-certificates de cai CA tren Linux." >&2
  exit 1
fi

echo "[INFO] Cap nhat $hostname -> 127.0.0.1 tren may server..."
hosts_tmp=$(mktemp)
trap 'rm -f "$hosts_tmp"' EXIT HUP INT TERM
awk -v host="$hostname" '
  /^[[:space:]]*#/ || NF == 0 { print; next }
  {
    out = $1; found = 0; aliases = 0
    for (i = 2; i <= NF; i++) {
      if ($i ~ /^#/) { for (; i <= NF; i++) out = out " " $i; break }
      if ($i == host) { found = 1; continue }
      out = out " " $i; aliases++
    }
    if (!found) print
    else if (aliases > 0) print out
  }
' /etc/hosts > "$hosts_tmp"
printf '%s %s\n' '127.0.0.1' "$hostname" >> "$hosts_tmp"
if ! cmp -s "$hosts_tmp" /etc/hosts; then
  echo '[INFO] Can quyen admin de cap nhat /etc/hosts.'
  sudo cp "$hosts_tmp" /etc/hosts
  if [ "$platform" = Darwin ]; then sudo dscacheutil -flushcache || true; fi
else
  echo '[INFO] Ten mien local da dung.'
fi

cd "$project_root"
make run ZTAS_OPEN_BROWSER=0

ca_file="runtime/caddy-data/pki/authorities/local/root.crt"
attempt=1
while [ ! -f "$ca_file" ] && [ "$attempt" -le 10 ]; do
  sleep 1
  attempt=$((attempt + 1))
done

if [ ! -f "$ca_file" ]; then
  echo "[ERROR] Khong tim thay CA. Xem runtime/caddy.stderr.log" >&2
  exit 1
fi

if [ -f runtime/ztas-local-ca.crt ] && ! cmp -s "$ca_file" runtime/ztas-local-ca.crt; then
  ca_backup=$(mktemp "runtime/ztas-local-ca.previous.XXXXXXXX.crt")
  cp -p runtime/ztas-local-ca.crt "$ca_backup"
  echo "[INFO] Da giu ban CA cu: $ca_backup"
fi
cp "$ca_file" runtime/ztas-local-ca.crt
if [ "$platform" = Darwin ]; then
  echo '[INFO] Can quyen admin de tin cay CA cua PoC trong System Keychain.'
  sudo security add-trusted-cert -d -r trustRoot \
    -k /Library/Keychains/System.keychain "$ca_file"
else
  sudo install -m 0644 "$ca_file" /usr/local/share/ca-certificates/ztas-local-ca.crt
  sudo update-ca-certificates
fi
curl --fail --silent --show-error --noproxy '*' --retry 4 --retry-connrefused --cacert "$ca_file" \
  "https://$hostname:8443/health" >/dev/null
sh scripts/create-client-bundle-macos.sh "$server_ip"

echo "[DONE] Dashboard: https://$hostname:8443/dashboard"
echo "[DONE] CA cho Ubuntu/Windows client: $project_root/runtime/ztas-local-ca.crt"
echo "[DONE] Tools cho may khach: $project_root/Client_PoC"
echo '[NEXT] Chia se NGUYEN thu muc Client_PoC cho may khach moi.'

login_url="https://$hostname:8443/login"
if [ "$platform" = Darwin ]; then
  open "$login_url" || true
elif [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && command -v xdg-open >/dev/null 2>&1; then
  xdg-open "$login_url" || true
fi
