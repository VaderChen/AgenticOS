#!/bin/sh
# 僅在全新的離線 Alpine 容器內使用，掛載 /agenticos 與編譯好的 /smoke。
set -eu
test -f /.dockerenv
data=/var/lib/agenticos-local-ai
test ! -e "$data"
mkdir -p /etc/runlevels/default
ln -s /etc/init.d/agenticos-local-ai-api /etc/runlevels/default/agenticos-local-ai-api
mkdir "$data" /run/agenticos-local-ai
adduser -D runner
chown runner /run/agenticos-local-ai
echo qwen3-0.6b >"$data/model-id"
umask 077
printf '%064d\n' 0 | tr 0 a >"$data/external-api-key"
printf '%064d\n' 0 | tr 0 b >"$data/api-key"
chown runner "$data"/*key
chmod 755 "$data"
su runner -s /bin/sh -c /smoke
