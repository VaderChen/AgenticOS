#!/bin/sh
set -eu

repo=$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
mkdir "$work/bin" "$work/vm" "$work/ns"
sed -e "s|/var/lib/agenticos-dev/webview-vm|$work/vm|g" \
    -e "s|/usr/local/libexec/agenticos-browser-sandbox|$work/native|g" \
    -e "s|/usr/local/libexec/agenticos-webview |$work/engine |g" \
    -e "s|/proc/self/ns|$work/ns|g" "$repo/linux/webview/launch" > "$work/launch"
cat > "$work/bin/unshare" <<'EOF'
#!/bin/sh
printf '%s\n' unshare >> "$TRACE"
exit "${UNSHARE_RESULT:-0}"
EOF
printf '%s\n' '#!/bin/sh' 'exit 0' > "$work/bin/bwrap"
cp "$work/bin/bwrap" "$work/bin/ldd"
cat > "$work/native" <<'EOF'
#!/bin/sh
if [ "$1" = --probe ]; then
    printf '%s\n' probe >> "$TRACE"
    exit "${PROBE_RESULT:-0}"
fi
printf '%s\n' image >> "$TRACE"
[ -e "$QA_NS/user" ] || exit 125
if [ "${NATIVE_RESULT:-0}" -eq 125 ]; then exit 125; fi
printf '%s\n' native-image
exit "${NATIVE_RESULT:-0}"
EOF
printf '%s\n' '#!/bin/sh' 'echo guest' > "$work/vm/start"
chmod 755 "$work/bin/"* "$work/native" "$work/vm/start"
export PATH="$work/bin:$PATH" TRACE="$work/trace" QA_NS="$work/ns"
launch() { sh "$work/launch" "$@"; }

# 缺少命名空間的舊板級核心一律走相容客體。
launch --probe | grep -Fxq 'sandbox=missing_namespace_user'
[ "$(launch)" = guest ]
for name in user pid mnt net ipc uts; do touch "$work/ns/$name"; done
: > "$TRACE"
launch --probe | grep -Fxq 'mode=native-image'
printf '%s\n' unshare probe | cmp - "$TRACE"
: > "$TRACE"
[ "$(UNSHARE_RESULT=1 PROBE_RESULT=125 launch)" = native-image ]
printf '%s\n' image | cmp - "$TRACE"
[ "$(NATIVE_RESULT=125 launch)" = guest ]
PROBE_RESULT=125 launch --probe | grep -Eq '^mode=(kvm|tcg)$'

status=0
output=$(NATIVE_RESULT=7 launch) || status=$?
[ "$status" -eq 7 ] && [ "$output" = native-image ]
printf '%s\n' '#!/bin/sh' 'echo native' > "$work/engine"
chmod 755 "$work/engine"
: > "$TRACE"
[ "$(launch)" = native ]
printf '%s\n' unshare | cmp - "$TRACE"
echo 'WebView 原生、映像沙箱、相容客體與啟動失敗處理均通過。'
