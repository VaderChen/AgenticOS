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
: "${GOCACHE:=$PWD/build/host/yourdesk-go-cache}"
mkdir -p "$GOCACHE"
export GOCACHE
(
    cd "$work"
    export GOWORK=off
    go mod init yourdesk/agenticos-peer
    language=$(awk '$1=="go" {print $2; exit}' "$upstream/go.mod")
    go mod edit -go="$language" -require=yourdesk@v0.0.0 -replace="yourdesk=$upstream"
    GOOS=linux GOARCH="$cpu" CGO_ENABLED=0 go build -mod=mod -trimpath -ldflags='-s -w' -o agenticos-yourdesk .
    GOOS=linux GOARCH="$cpu" CGO_ENABLED=0 go list -mod=mod -deps \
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
