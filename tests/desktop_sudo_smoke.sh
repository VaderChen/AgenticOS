#!/bin/sh
# 限隔離 Alpine 容器。使用一次性測試帳號與測試密碼，不寫入主機。
set -eu
[ -f /.dockerenv ] && [ -d /testrepo ] && [ -x /wrapper ] || exit 2
apk --no-network --repositories-file /dev/null add /testrepo/sudo-*.apk >/dev/null
adduser -D agenticos
adduser -D operator
secret=$(head -c 24 /dev/urandom | base64)
printf 'operator:%s\n' "$secret" |chpasswd
printf '%s\n' 'Defaults:agenticos runaspw,runas_default=operator,timestamp_timeout=0' 'agenticos ALL=(root) PASSWD: ALL' >/etc/sudoers.d/80-desktop-password
chmod 440 /etc/sudoers.d/80-desktop-password
visudo -c
install -Dm755 /wrapper /opt/agenticos/terminal-bin/sudo
invoke(){
 printf '%s\n' "$secret" | su agenticos -c "PATH=/opt/agenticos/terminal-bin:/usr/bin:/bin; $1"
}
if invoke '/usr/bin/sudo -S id -u' 2>/dev/null; then exit 1; fi
[ "$(invoke 'sudo -S id -u')" = 0 ]
[ "$(invoke 'sudo -S -u root id -u')" = 0 ]
if invoke 'sudo -S -u operator id -u' 2>/dev/null; then exit 1; fi
if invoke 'sudo -n id -u' 2>/dev/null; then exit 1; fi
echo '已驗證密碼、執行身分、明確指定帳號及拒絕免密碼操作'
