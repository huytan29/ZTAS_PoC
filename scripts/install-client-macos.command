#!/usr/bin/env sh
set -eu

# Finder double-click entry point. macOS opens Terminal and asks once for the
# local administrator password needed to add the CA to System Keychain.
bundle_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$bundle_dir/ztas-client-config.sh"
ZTAS_SERVER_IP=$(printf '%s' "${ZTAS_SERVER_IP:-}" | tr -d '\r')
ZTAS_DNS_MODE=$(printf '%s' "${ZTAS_DNS_MODE:-}" | tr -d '\r')

ZTAS_HTTPS_PORT=$(printf '%s' "${ZTAS_HTTPS_PORT:-8443}" | tr -d '\r')

[ -n "$ZTAS_SERVER_IP" ] || {
  echo '[ERROR] Bo cai dat thieu IP server. Hay yeu cau admin tao lai Client_PoC.' >&2
  exit 1
}

sudo sh "$bundle_dir/provision-client-macos.sh" "$ZTAS_SERVER_IP" \
  "$bundle_dir/ztas-local-ca.crt" "$ZTAS_DNS_MODE" "$ZTAS_HTTPS_PORT"

open "https://ztas.ptit:$ZTAS_HTTPS_PORT/connect-device"
echo '[DONE] Da mo trinh duyet den trang ket noi thiet bi.'
