#!/bin/sh
# 在離線 Alpine 的私有目錄模擬供應商與服務，攔截任何安裝或全檔校驗。
set -eu
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
export root
mkdir -p "$root/data/qwen4-35b-a3b" "$root/tools" "$root/etc"
export PATH="$root/tools:$PATH"
sed -e "s|/opt/agenticos/agenticos|$root/agent|g" \
    -e "s|/var/lib/agenticos-local-ai|$root/data|g" \
    -e "s|/var/log/agenticos-local-ai.log|$root/service.log|g" \
    -e "s|/etc/agenticos/local-ai.pending.json|$root/pending|g" \
    -e "s|/etc/runlevels/default|$root/etc|g" \
    -e "s|/sys/bus/pci/devices|$root/devices|g" \
    -e "s|/usr/bin/curl|$root/tools/curl|g" \
    linux/installer/local-ai >"$root/helper"
cat >"$root/agent" <<'AGENT'
#!/bin/sh
set -eu
echo "$*" >>"$root/calls"
[ "$1" = --provider-setup ]
case "$2" in
  local-model)
    echo "Qwen4-35B-A3B modern qwen4-35b-a3b 2048 256 128 0 0"
    echo "4 unused part1.gguf unused"
    echo "4 unused part2.gguf unused" ;;
  local-profile) echo '{}' ;;
  prepare-local) touch "$root/pending" ;;
  write-local-key) echo fixture ;;
  check-local) [ ! -e "$root/unhealthy" ] ;;
  activate-local) [ ! -e "$root/reject" ] ;;
  *) exit 9 ;;
esac
AGENT
cat >"$root/tools/mock" <<'MOCK'
#!/bin/sh
set -eu
name=${0##*/}
echo "$name $*" >>"$root/calls"
case "$name" in
  apk|sha256sum|curl) touch "$root/forbidden"; exit 12 ;;
  rc-service) if [ "$2" = restart ]; then rm -f "$root/unhealthy"; fi ;;
esac
MOCK
chmod +x "$root/helper" "$root/agent" "$root/tools/mock"
for cmd in apk sha256sum curl rc-service rc-update chown wget; do ln -s mock "$root/tools/$cmd"; done
model=qwen4-35b-a3b
echo "$model" >"$root/data/model-id"
for part in 1 2; do printf test >"$root/data/$model/part$part.gguf"; done
select_model() {
  : >"$root/calls"
  "$root/helper" installed --existing "$model" "$@" >"$root/progress"
}
select_model codex keep
grep -qx 'reuse -1' "$root/progress"
grep -qx 'ready 100' "$root/progress"
grep -q 'activate-local installed codex keep$' "$root/calls"
! grep -qE 'rc-service|write-local-key' "$root/calls" || exit 1
[ ! -e "$root/pending" ]
select_model
grep -q 'activate-local installed$' "$root/calls"
touch "$root/unhealthy"
select_model claudecode remove
grep -q 'rc-service agenticos-local-ai restart' "$root/calls"
grep -q 'activate-local installed claudecode remove$' "$root/calls"
echo prior >"$root/data/model-id"
echo old >"$root/data/api-key"
touch "$root/reject"
if select_model antigravity keep; then exit 1; fi
grep -qx prior "$root/data/model-id"
grep -qx old "$root/data/api-key"
rm "$root/reject"
select_model antigravity keep
grep -qx "$model" "$root/data/model-id"
printf bad >"$root/data/$model/part2.gguf"
if select_model local keep; then exit 1; fi
if grep -qE 'activate-local|rc-service' "$root/calls"; then exit 1; fi
[ ! -e "$root/forbidden" ]
echo '已安裝模型重選、沿用服務、離線切換、故障復原、拒絕不完整分片通過'
