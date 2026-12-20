#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
arch=${1:?請指定 ARM64 或 X64}
upstream=${2:?請指定 YourDesk 原始碼目錄}
case "$arch" in ARM64) cpu=arm64;; X64) cpu=amd64;; *) exit 2;; esac
upstream=$(CDPATH='' cd "$upstream" && pwd -P)
grep -qx 'module yourdesk' "$upstream/go.mod"
revision=$(git -C "$upstream" rev-parse HEAD)
out=${3:-dist/yourdesk-$arch}
mkdir -p "$out"
out=$(CDPATH='' cd "$out" && pwd -P)
work=$(mktemp -d "$TMPDIR/agenticos-yourdesk.XXXXXX")
trap 'rm -rf "$work"' EXIT
cp apps/yourdesk/peer.go apps/yourdesk/host.go apps/yourdesk/video_worker.go "$upstream/go.sum" "$work/"
python3 - "$upstream/internal/clipboard" "$PWD/apps/yourdesk/clipboard_linux.go.in" "$work/sync.go.in" >"$work/clipboard.json" <<'PYTHON'
import json,sys,os
from pathlib import Path
root,adapter=sys.argv[1:3]
# 原生接收端會捨棄 hello 之前的 begin。桌面主機收到檢視端的 hello
# 後才宣告就緒，避免剛連線就貼上的第一筆附件逾時。保留原生收送協定。
src=Path(root)/"sync.go"
out=Path(sys.argv[3])
watch=src.read_text()
gate="if s.peer.ClipboardReady() && s.clipCtx.Err() == nil {"
if watch.count(gate)!=1:
    sys.exit("原生剪貼簿握手已變更，請核對桌面主機的就緒條件")
out.write_text(watch.replace(gate,"if (activeDesktop.Load() == nil || s.remote.Load()) && s.peer.ClipboardReady() && s.clipCtx.Err() == nil {"))
json.dump({"Replace":{os.path.join(root,"native_other.go"):adapter,os.path.join(root,"pull_other.go"):"",str(src):str(out)}},sys.stdout)
PYTHON
: "${GOCACHE:=$PWD/build/host/yourdesk-go-cache}"
mkdir -p "$GOCACHE"
export GOCACHE
(
    cd "$work"
    export GOWORK=off
    go mod init yourdesk/agenticos-peer
    language=$(awk '$1=="go" {print $2; exit}' "$upstream/go.mod")
    go mod edit -go="$language" -require=yourdesk@v0.0.0 -replace="yourdesk=$upstream"
    GOOS=linux GOARCH="$cpu" CGO_ENABLED=0 go build -overlay=clipboard.json -mod=mod -trimpath -ldflags='-s -w' -o agenticos-yourdesk .
    GOOS=linux GOARCH="$cpu" CGO_ENABLED=0 go list -overlay=clipboard.json -mod=mod -deps \
        -f '{{with .Module}}{{.Path}} {{.Dir}}{{end}}' . | LC_ALL=C sort -u >modules
)
while IFS=' ' read -r module directory; do
    [ -n "$module" ] && [ -n "$directory" ] || continue
    for notice in "$directory"/LICENSE* "$directory"/NOTICE* "$directory"/COPYING*; do
        [ -f "$notice" ] || continue
        mkdir -p "$out/licenses/$module"
        install -m 644 "$notice" "$out/licenses/$module/"
    done
done <"$work/modules"
mkdir -p "$out/licenses/yourdesk"
install -m 644 "$upstream"/LICENSE*.md "$out/licenses/yourdesk/"
install -m 755 apps/yourdesk/install.sh "$out/install"
printf '%s\n' "$revision" >"$out/yourdesk-source-revision"
printf '%s\n' "$cpu" >"$out/architecture"
install -m 755 "$work/agenticos-yourdesk" "$out/agenticos-yourdesk"
printf '%s\n' "$out/agenticos-yourdesk"
