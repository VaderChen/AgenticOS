#!/bin/sh
# 隔離容器內使用上游 AdaptiveIconDemo，掛載於 /sample.apk。
set -eu
bin=/opt/agenticos/agenticos
test "$(id -u)" != 0
if test "${1:-}" != session; then test -f /sample.apk; fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
printf 'not an APK' > "$work/broken.apk"
cat >"$work/request" <<'JSON'
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"android-smoke","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"android_status","arguments":{}}}
{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"android_apk_info","arguments":{"path":"/sample.apk"}}}
{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"android_open","arguments":{"path":"/sample.apk"}}}
JSON
if test "${1:-}" = session; then
    head -4 "$work/request" | "$bin" --mcp --allow android_status >"$work/out"
    grep '"id":3,' "$work/out" >"$work/summary"
    for key in state end_reason black_frame width height frames; do
        expected=$(printf '%s' "$2" | grep -o "\"$key\":[^,}]*" | head -1)
        test -n "$expected"
        grep -Fq "$expected" "$work/summary"
    done
    echo 'MCP 已核對 Android 視窗狀態及完整畫格'
    exit 0
fi
if test "${1:-}" = "launch"; then
    "$bin" --mcp --allow android_status,android_apk_info,android_open <"$work/request" >"$work/out"
    grep '"id":3,' "$work/out" | grep -q '"state":"idle"'
    grep '"id":5,' "$work/out" | grep -q '"accepted":true'
    grep '"id":5,' "$work/out" | grep -q '"ready":null'
    echo 'MCP 已取得 Android 桌面的受理回覆'
    exit 0
fi
"$bin" --mcp --allow android_status,android_apk_info <"$work/request" >"$work/out"
grep '"id":2,' "$work/out" | grep -q '"name":"android_apk_info"'
if grep '"id":2,' "$work/out" | grep -q '"name":"android_open"'; then exit 1; fi
grep '"id":3,' "$work/out" | grep -q '"desktop_components_present":true'
grep '"id":3,' "$work/out" | grep -q '"state":"unavailable"'
grep '"id":4,' "$work/out" | grep -q '"libraries_by_abi":{}'
grep '"id":4,' "$work/out" | grep -q '"apklayer_path":'
grep '"id":4,' "$work/out" | grep -q '"package":"com.example.adaptiveicondemo"'
grep '"id":4,' "$work/out" | grep -q '"min_sdk":26'
grep '"id":4,' "$work/out" | grep -q '"target_sdk":33'
grep '"id":4,' "$work/out" | grep -q '"version_code":1'
grep '"id":4,' "$work/out" | grep -q '"version_name":"1.0"'
grep '"id":4,' "$work/out" | grep -q '"dex_files":2'
grep '"id":4,' "$work/out" | grep -q '"executed":false'
grep '"id":4,' "$work/out" | grep -q '"native_abi_matches":null'
grep '"id":5,' "$work/out" | grep -Eq '"error":|"isError":true'
"$bin" --android --check "$work/broken.apk" --json >"$work/error" && exit 1
grep -q '"dispatched":false' "$work/error"
"$bin" --android --desktop /sample.apk --json >"$work/error" && exit 1
grep -q '"dispatched":false' "$work/error"
echo 'MCP 唯讀清單、APK 結構、停用啟動、損毀檔案與桌面離線通過'
