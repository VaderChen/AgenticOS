#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
. scripts/build-env.sh
out=$PWD/build/chat-web
mkdir -p "$out"
export GOCACHE=$out/go-cache
zig cc -target x86_64-linux-musl -static -Os -Wall -Wextra -Werror linux/chat-web/auth/verify.c -o "$out/verify"
cd linux/chat-web
GOOS=linux GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o "$out/server" .
GOOS=linux GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o "$out/modelpool" ./modelpool
