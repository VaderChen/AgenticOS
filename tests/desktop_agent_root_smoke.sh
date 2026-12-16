#!/bin/sh
# 僅在一次性、無網路、沒有正式設定的 Linux 測試容器執行。
set -eu
test -f /.dockerenv
test "$(id -u)" = 0
test ! -e /etc/agenticos
test ! -e /usr/local/bin/codex
mkdir -m 700 /etc/agenticos
mkdir -p /usr/local/bin
if ! id agenticos >/dev/null 2>&1; then
    echo 'agenticos:x:1000:1000::/home/agenticos:/bin/sh' >>/etc/passwd
    mkdir -p /home/agenticos
    chown 1000:1000 /home/agenticos
fi
cat >/usr/local/bin/codex <<'APP'
#!/bin/sh
set -eu
if test "$(id -u)" != 0; then
    test "$HOME" != /root
    test "$*" = 'login status'
    echo 'Not logged in' >&2
    exit 1
fi
test "$HOME" = /root
test "$PWD" = /root
test "$USER" = root
case "$*" in
  'login status') echo 'Logged in using ChatGPT' >&2;;
  *mcp_servers.agenticos*--desktop-agent*) echo ok;;
  *) exit 2;;
esac
APP
chmod 755 /usr/local/bin/codex
manager=$1
policy=/etc/agenticos/desktop-agent-root
desktop_agent() { "$manager" --provider-setup account-run installed codex; }
check_status() {
    state=$("$manager" --online-agents --desktop-login-status codex)
    echo "$state" | grep -q "\"scope\":\"$1\""
    echo "$state" | grep -q "\"login\":\"$2\""
    test "$(printf 'codex\n' | "$manager" --provider-setup account-status installed)" = "$(printf 'account\t%s' "$2")"
    "$manager" --provider-setup account-list installed </dev/null | grep -q "$(printf '^client\tcodex\t%s\t' "$2")"
    "$manager" --online-agents --login-status codex | grep -q '"login":"signed-out"'
}
check_user() {
    if desktop_agent 2>/dev/null; then exit 3; fi
    check_status user signed-out
}
check_user
echo claude >"$policy"
check_user
printf 'codex\n\n' >"$policy"
check_user
echo codex >"$policy"
chmod 666 "$policy"
check_user
chmod 600 "$policy"
mv "$policy" "$policy.real"
ln -s "$policy.real" "$policy"
check_user
mv -f "$policy.real" "$policy"
chmod 777 /etc/agenticos
check_user
chmod 700 /etc/agenticos
test "$(desktop_agent)" = ok
check_status root signed-in
chmod 777 /usr/local/bin/codex
if desktop_agent 2>/dev/null; then exit 5; fi
check_status root unknown
echo '桌面身分、登入狀態、一般帳號隔離、MCP 與不安全設定拒絕測試通過'
