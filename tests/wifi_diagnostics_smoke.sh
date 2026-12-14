#!/bin/sh
# 需要 Linux sysfs、agenticos 與 agenticos-monitor。無須連接無線網路。
set -eu
agenticos-monitor wifi-diagnostics | grep -q '無線介面'
if agenticos-monitor wifi-diagnostics --unknown >/dev/null 2>&1; then exit 1; fi
for query in 找不到無線網卡 'missing wifi adapter'; do
    agenticos --find-tools "$query" --limit 1 --json | grep -q wifi_diagnostics
done
result=$(agenticos --mcp --allow wifi_diagnostics <<'EOF'
{"jsonrpc":"2.0","method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","method":"tools/call","id":2,"params":{"name":"wifi_diagnostics","arguments":{}}}
EOF
)
case "$result" in *'"isError":true'*) exit 1;; esac
for key in wireless_interfaces wlan_switches pci_candidates aliases_available truncated; do
    printf '%s\n' "$result" | tail -1 | grep -q "$key"
done
echo 'Wi-Fi 診斷 CLI 與 MCP 通過'
