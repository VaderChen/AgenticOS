#!/bin/sh
# 測試端和主機必須位於專用的 Docker internal 網路，並共用 /check。
set -eu
test -f /.dockerenv
test ! -e /run/openrc/softlevel
legacy=${AOS_FIREWALL_BACKEND:-nftables}
dual=${AOS_FIREWALL_DUALSTACK:-0}

address6() { ip -6 addr show dev eth0 | awk '/scope global/{split($2,a,"/"); print a[1]; exit}'; }

wait_for() {
    for count in $(seq 1 "${AOS_FIREWALL_WAIT_ATTEMPTS:-30}"); do "$@" && return 0; sleep 1; done
    return 1
}

if [ "${1:-}" = client ]; then
    hostname -i | awk '{print $1}' > /check/client.tmp
    if [ "$dual" = 1 ]; then address6 > /check/client.ip6; test -s /check/client.ip6; fi
    mv /check/client.tmp /check/client.ip
    wait_for test -f /check/ready
    server=$(cat /check/server.ip)
    ping -c 1 -W 2 "$server"
    curl --noproxy '*' -fsSk --max-time 3 "https://$server:19443/redfish/v1/" | grep -q 'AgenticOS Redfish'
    ssh-keyscan -T 3 -p 19222 "$server" 2>/dev/null | awk '/ssh-ed25519/ { found=1 } END {exit !found}'
    IPMI_PASSWORD=$(cat /check/password) ipmitool -I lanplus -C 3 -L USER -E -U reader \
        -H "$server" -p 19624 -R 1 -N 2 mc info | grep -q 'IPMI Version'
    curl --noproxy '*' -fsS --max-time 3 "http://$server:19082/" | grep -q firewall-ok
    if curl --noproxy '*' -fsS --max-time 2 "http://$server:19081/"; then exit 1; fi
    if [ "$dual" = 1 ]; then
        server6=$(cat /check/server.ip6)
        curl --noproxy '*' -fsS --max-time 3 "http://[$server6]:19083/" | grep -q firewall-ok
        if curl --noproxy '*' -fsS --max-time 2 "http://[$server6]:19084/"; then exit 1; fi
    fi
    if [ "$legacy" = iptables-legacy ]; then
        # 即使 AgenticOS 已放行，其他 INPUT 規則仍可拒絕同一個來源。
        if curl --noproxy '*' -fsS --max-time 2 "http://$server:19085/"; then exit 1; fi
    fi
    touch /check/packet.ok
    wait_for test -f /check/paused
    if curl --noproxy '*' -fsS --max-time 2 "http://$server:19082/"; then exit 1; fi
    touch /check/paused.ok
    wait_for test -f /check/resumed
    curl --noproxy '*' -fsS --max-time 3 "http://$server:19082/" | grep -q firewall-ok
    touch /check/resumed.ok
    wait_for test -f /check/redfish.paused
    if curl --noproxy '*' -fsSk --max-time 2 "https://$server:19443/redfish/v1/"; then exit 1; fi
    IPMI_PASSWORD=$(cat /check/password) ipmitool -I lanplus -C 3 -L USER -E -U reader \
        -H "$server" -p 19624 -R 1 -N 2 mc info | grep -q 'IPMI Version'
    touch /check/redfish.paused.ok
    wait_for test -f /check/redfish.resumed
    curl --noproxy '*' -fsSk --max-time 3 "https://$server:19443/redfish/v1/" | grep -q 'AgenticOS Redfish'
    touch /check/redfish.resumed.ok
    wait_for test -f /check/interface.matched
    curl --noproxy '*' -fsS --max-time 3 "http://$server:19082/" | grep -q firewall-ok
    if [ "$dual" = 1 ]; then
        curl --noproxy '*' -fsS --max-time 3 "http://[$server6]:19083/" | grep -q firewall-ok
    fi
    touch /check/interface.matched.ok
    wait_for test -f /check/interface.restricted
    if curl --noproxy '*' -fsS --max-time 2 "http://$server:19082/"; then exit 1; fi
    if [ "$dual" = 1 ] && curl --noproxy '*' -fsS --max-time 2 "http://[$server6]:19083/"; then exit 1; fi
    touch /check/interface.restricted.ok
    wait_for test -f /check/interface.restored
    curl --noproxy '*' -fsS --max-time 3 "http://$server:19082/" | grep -q firewall-ok
    if [ "$dual" = 1 ]; then
        curl --noproxy '*' -fsS --max-time 3 "http://[$server6]:19083/" | grep -q firewall-ok
    fi
    touch /check/interface.restored.ok
    wait_for test -f /check/ports.ready
    for port in 19081 19082; do
        curl --noproxy '*' -fsS --max-time 3 "http://$server:$port/" | grep -q firewall-ok
    done
    if [ "$dual" = 1 ]; then
        for port in 19083 19084; do
            curl --noproxy '*' -fsS --max-time 3 "http://[$server6]:$port/" | grep -q firewall-ok
        done
    fi
    IPMI_PASSWORD=$(cat /check/password) ipmitool -I lanplus -C 3 -L USER -E -U reader \
        -H "$server" -p 19624 -R 1 -N 2 mc info | grep -q 'IPMI Version'
    touch /check/ports.ready.ok
    wait_for test -f /check/ports.restricted
    for port in 19081 19082; do
        if curl --noproxy '*' -fsS --max-time 2 "http://$server:$port/"; then exit 1; fi
    done
    if IPMI_PASSWORD=$(cat /check/password) ipmitool -I lanplus -C 3 -L USER -E -U reader \
        -H "$server" -p 19624 -R 1 -N 2 mc info; then exit 1; fi
    touch /check/ports.restricted.ok
    wait_for test -f /check/ports.resumed
    curl --noproxy '*' -fsS --max-time 3 "http://$server:19081/" | grep -q firewall-ok
    touch /check/ports.resumed.ok
    exit 0
fi

test "${1:-}" = server
agent=/bin-test/agenticos
monitor=/bin-test/agenticos-monitor
firewall() { "$agent" --firewall "$@"; }
public_summary() { su -s /bin/sh aos-summary-reader -c '/bin-test/agenticos --firewall summary'; }
public_status() { su -s /bin/sh aos-summary-reader -c '/bin-test/agenticos --firewall status'; }
table() {
    if [ "$legacy" = iptables-legacy ]; then
        iptables-legacy-save -t filter | grep -E '^:AOS_FIREWALL_INPUT |^-A AOS_FIREWALL_INPUT '
    else nft list table inet agenticos_firewall
    fi
}
has() { table | grep -Fq "$1"; }
service_rule() {
    if [ "$legacy" = iptables-legacy ]; then
        table | grep -Eq -- "--dport $2 .*--comment \"?$1\"? -j RETURN"
    else
        has "dport $2 accept comment \"$1\""
    fi
}
has_port() { has "dport $1 "; }
gone_port() { ! has_port "$1"; }
service_gone() { ! service_rule "$@"; }

unmanaged() {
    if [ "$legacy" = iptables-legacy ]; then
        iptables-legacy -C INPUT -s "$client" -p tcp --dport 19085 -j AOS_TEST_KEEP &&
        iptables-legacy -C AOS_TEST_KEEP -j DROP && ip6tables-legacy -C AOS_TEST_KEEP -j RETURN
    else nft list table inet smoke_unmanaged >/dev/null
    fi
}

test ! -e /etc/agenticos
mkdir -m 700 /etc/agenticos
adduser -S -D -H aos-summary-reader
public_summary | jq -e '.observation == "unavailable" and .active == null'
dir=$(mktemp -d)
cd "$dir"
watch= bmc= sshd= web1= web2= web3= web4= web5= yourdesk=
cleanup() {
    result=$?
    trap - EXIT
    if [ "$result" -ne 0 ]; then
        table 2>/dev/null || :
        ps -o pid,comm,args | grep -E 'sshd|agenticos-yourdesk' || :
        for process in /proc/[0-9]*/comm; do
            case "$(cat "$process" 2>/dev/null || :)" in
                *sshd*|*yourd*|*rosetta*)
                    printf '%s ' "$process"
                    readlink "${process%/comm}/exe" || :
                    ;;
            esac
        done
    fi
    for pid in $watch $bmc $sshd $web1 $web2 $web3 $web4 $web5 $yourdesk; do kill "$pid" 2>/dev/null || :; done
    if [ -n "$watch" ]; then wait "$watch" 2>/dev/null || :; fi
    [ ! -f watch.log ] || cat watch.log
    [ ! -f bmc.log ] || cat bmc.log
}
trap cleanup EXIT
server=$(hostname -i | awk '{print $1}')
printf '%s\n' "$server" > /check/server.ip
wait_for test -f /check/client.ip
client=$(cat /check/client.ip)
detected=$legacy
if [ "$legacy" = iptables-legacy ]; then
    if [ -x /usr/sbin/nft ]; then
        # 模擬能讀取 nftables 表格，但核心拒絕規則試算的舊版介面。
        mv /usr/sbin/nft /usr/sbin/nft-smoke-native
        printf '%s\n' '#!/bin/sh' '[ "$1" = -j ] || exit 1' 'exec /usr/sbin/nft-smoke-native "$@"' > /usr/sbin/nft
        chmod 755 /usr/sbin/nft
        detected=nftables
    fi
    iptables-legacy -N AOS_TEST_KEEP
    iptables-legacy -A AOS_TEST_KEEP -j DROP
    iptables-legacy -A INPUT -s "$client" -p tcp --dport 19085 -j AOS_TEST_KEEP
    ip6tables-legacy -N AOS_TEST_KEEP
    ip6tables-legacy -A AOS_TEST_KEEP -j RETURN
else
    nft add table inet smoke_unmanaged
    # 同名空表缺少入站防護鏈，不能算成核心已防護。
    nft add table inet agenticos_firewall
fi
firewall status | jq -e --arg backend "$detected" '.backend and .engine == $backend and (.enabled|not) and (.active|not)'
firewall status | jq -e 'has("blocked") | not'
"$agent" --firewall watch >watch.log 2>&1 & watch=$!
wait_for test -e /run/agenticos-firewall-watch.lock
firewall allow tcp 19081 192.0.2.9 >/dev/null
firewall allow tcp 19082 "$client" >/dev/null
firewall allow udp 19690 2001:db8:1:2::cafe/64 >/dev/null
if [ "$dual" = 1 ]; then
    address6 > /check/server.ip6
    test -s /check/server.ip6
    firewall allow tcp 19083 "$(cat /check/client.ip6)" >/dev/null
    firewall allow tcp 19084 2001:db8::7 >/dev/null
fi
[ "$legacy" != iptables-legacy ] || firewall allow tcp 19085 "$client" >/dev/null
if [ "$legacy" = iptables-legacy ]; then
    iptables-legacy -N AOS_FIREWALL_INPUT
    iptables-legacy -A AOS_FIREWALL_INPUT -j RETURN
    if firewall enable; then exit 1; fi
    iptables-legacy -C AOS_FIREWALL_INPUT -j RETURN
    iptables-legacy -F AOS_FIREWALL_INPUT
    iptables-legacy -X AOS_FIREWALL_INPUT
fi
firewall enable | jq -e --arg backend "$legacy" '.enabled and .active and .engine == $backend'
if [ "$legacy" = iptables-legacy ]; then
    ip6tables-legacy -C AOS_FIREWALL_INPUT -s 2001:db8:1:2::/64 -p udp --dport 19690 -m comment --comment manual -j RETURN
    if [ -f /usr/sbin/nft-smoke-native ]; then
        mv -f /usr/sbin/nft-smoke-native /usr/sbin/nft
        firewall status | jq -e '.enabled and .active and .engine == "iptables-legacy"'
        if nft list table inet agenticos_firewall 2>/dev/null; then exit 1; fi
    fi
else
    has 'ip6 saddr 2001:db8:1:2::/64 udp dport 19690'
    jq 'del(.engine)' /etc/agenticos/firewall.json > /etc/agenticos/firewall.smoke
    mv /etc/agenticos/firewall.smoke /etc/agenticos/firewall.json
    firewall status | jq -e '.enabled and .active and .engine == "nftables"'
fi
if firewall allow invalid 1; then exit 1; fi
if firewall allow udp 19690 '2001:db8::/129'; then exit 1; fi
unmanaged

echo firewall-ok > index.html
busybox-extras httpd -f -p 19081 -h "$dir" & web1=$!
busybox-extras httpd -f -p 19082 -h "$dir" & web2=$!
if [ "$dual" = 1 ]; then
    busybox-extras httpd -f -p '[::]:19083' -h "$dir" & web3=$!
    busybox-extras httpd -f -p '[::]:19084' -h "$dir" & web4=$!
fi
if [ "$legacy" = iptables-legacy ]; then busybox-extras httpd -f -p 19085 -h "$dir" & web5=$!; fi
ssh-keygen -A >/dev/null
mkdir -p /run/sshd
/usr/sbin/sshd -D -e -p 19222 -o ListenAddress="$server" -o PermitRootLogin=no & sshd=$!
ssh_ready() { netstat -ltn | grep -q ':19222 '; }
wait_for ssh_ready
ssh_linked=true
if [ "${AOS_FIREWALL_EMULATED:-0}" = 1 ] && [ "$(readlink "/proc/$sshd/exe")" = /dev/null ]; then
    # 外架構容器將可執行檔連結藏在轉譯器後，保留原生環境的程序身分檢查。
    ssh_linked=false
    firewall allow tcp 19222 "$client" >/dev/null
    echo '此轉譯容器以手動 SSH 規則驗證封包，程序連動由原生架構驗證。'
else
    wait_for service_rule ssh 19222
fi

addgroup -S agenticos-bmc-ipmi
adduser -S -D -H -G agenticos-bmc-ipmi -s /sbin/nologin agenticos-bmc-ipmi
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 \
    -subj /CN=bmc.test -addext "subjectAltName=IP:$server" -keyout server.key -out server.crt 2>/dev/null
"$monitor" listener port ipmi 19624 >/dev/null
"$monitor" listener port redfish 19443 >/dev/null
"$monitor" listener configure ipmi "$server" reader "$client" > /check/password
"$monitor" listener configure redfish "$server" manager server.crt server.key "$client" >/dev/null
"$monitor" listener serve >bmc.log 2>&1 & bmc=$!
if [ "$legacy" = iptables-legacy ]; then
    legacy_bmc() { iptables-legacy -C AOS_FIREWALL_INPUT -s "$client" -d "$server" -p "$2" --dport "$3" -m comment --comment "$1" -j RETURN; }
    wait_for legacy_bmc ipmi udp 19624
    wait_for legacy_bmc redfish tcp 19443
else
    wait_for has "ip daddr $server ip saddr $client udp dport 19624 accept comment \"ipmi\""
    wait_for has "ip daddr $server ip saddr $client tcp dport 19443 accept comment \"redfish\""
fi

# 有效的 Redfish 程序狀態仍需由 root 公布，且不可被其他帳號修改。
redfish_report=/run/agenticos-bmc/redfish.status
chmod 666 "$redfish_report"
wait_for service_gone redfish 19443
service_rule ipmi 19624
chmod 644 "$redfish_report"
wait_for service_rule redfish 19443

if [ -f /peer/agenticos-yourdesk ] && $ssh_linked; then
    mkdir -p /opt/agenticos/yourdesk
    cp /peer/agenticos-yourdesk /opt/agenticos/yourdesk/
    adduser -S -D -h /home/agenticos agenticos
    identity=/home/agenticos/.config/YourDesk/direct-tls/identity.pem
    install -d -m 700 -o agenticos "$(dirname "$identity")"
    # 容器與實機硬體識別隔離，提供獨立的測試 TLS 身分。
    openssl req -x509 -newkey ed25519 -nodes -days 1 -subj /CN=localhost \
        -addext subjectAltName=DNS:localhost -keyout peer.key -out peer.crt 2>/dev/null
    cat peer.key peer.crt > "$identity"
    chown agenticos "$identity"
    chmod 600 "$identity"
    printf 'AAAAAAAAAAAAAAAAAAAAAAAA\000' > pairing
    su -s /bin/sh agenticos -c 'exec /opt/agenticos/yourdesk/agenticos-yourdesk --host' < pairing & yourdesk=$!
    wait_for service_rule yourdesk 47823
fi

summary_with_services() {
    public_summary | jq -e --arg backend "$legacy" '
        .observation == "recent" and .enabled and .active and .engine == $backend
        and .configured_manual_rule_count >= 3 and .applied_exceptions.manual >= 3
        and .applied_exceptions.ipmi > 0 and .applied_exceptions.redfish > 0
        and (has("rules") or has("source") or has("destination") or has("port") | not)'
}
wait_for summary_with_services

touch /check/ready
wait_for test -f /check/packet.ok
firewall status | jq -e '.observation == "live" and .observed_ms_ago == 0 and (.blocked | .packets > 0 and .bytes >= .packets)'
firewall status --ui-stats | awk -F '\t' '$1=="B" && $2>0 && $3>=$2 {found=1} END {exit !found}'
firewall status --ui | awk -F '\t' '$1=="B" {exit 1}'
before_count=$(firewall status | jq -er '.blocked.packets')
# 定期查核不得把封包計數當成規則漂移。
sleep 11
firewall status | jq -e --argjson before "$before_count" '.blocked.packets >= $before'
public_counts() {
    public_summary | jq -e --argjson before "$before_count" '
      .observation == "recent" and .active and .observed_ms_ago <= 18000
      and .paused_manual_rule_count == 0 and .blocked.packets >= $before'
}
wait_for public_counts
# 正常安裝的設定目錄可讀，管理服務與摘要檔案仍各自維持其權限。
chmod 755 /etc/agenticos
public_status | jq -e --arg backend "$legacy" --argjson before "$before_count" '
  .observation == "recent" and .active and .engine == $backend and .blocked.packets >= $before'
chmod 700 /etc/agenticos
if [ -x /bin-test/tool-lookup ]; then
    su -s /bin/sh aos-summary-reader -c 'AOS_TEST_FIREWALL_ACTIVE=1 /bin-test/tool-lookup --exact firewall_status_is_discoverable_and_read_only'
fi
firewall pause tcp 19082 "$client" | jq -e '
    .enabled and .active and (.paused_rules | any(.protocol == "tcp" and .port == 19082))
    and (.rules | all(.port != 19082))'
gone_port 19082
public_summary | jq -e '.observation == "recent" and .paused_manual_rule_count == 1'
firewall status --ui | awk -F '\t' '$1=="P" && $2=="manual" && $3=="tcp" && $4==19082 {found=1} END {exit !found}'
touch /check/paused
wait_for test -f /check/paused.ok
firewall resume tcp 19082 "$client" | jq -e '
    .enabled and .active and (has("paused_rules") | not)
    and (.rules | any(.service == "manual" and .port == 19082))'
has_port 19082
touch /check/resumed
wait_for test -f /check/resumed.ok
firewall pause-service redfish | jq -e '
    .paused_services == ["redfish"] and ([.rules[] | select(.service == "redfish")] | length == 0)
    and any(.rules[]; .service == "ipmi")'
firewall status --ui-services | awk -F '\t' '$1=="A" && $2=="redfish" && $3=="0" {found=1} END {exit !found}'
firewall status --ui | awk -F '\t' '$1=="A" {exit 1}'
if firewall pause-service manual; then exit 1; fi
firewall restore
service_gone redfish 19443
service_rule ipmi 19624
touch /check/redfish.paused
wait_for test -f /check/redfish.paused.ok
firewall resume-service redfish | jq -e '
    (has("paused_services") | not) and any(.rules[]; .service == "redfish" and .port == 19443)'
service_rule redfish 19443
touch /check/redfish.resumed
wait_for test -f /check/redfish.resumed.ok
firewall replace tcp 19082 "$client" tcp 19082 "$client" --interface eth0 | jq -e '
    .active and any(.rules[]; .port == 19082 and .interface == "eth0")'
if [ "$dual" = 1 ]; then
    source6=$(cat /check/client.ip6)
    firewall replace tcp 19083 "$source6" tcp 19083 "$source6" --interface eth0 >/dev/null
fi
firewall status --ui-interfaces | awk -F '\t' '$1=="R" && $4==19082 && $7=="eth0" {found=1} END {exit !found}'
firewall status --ui-services | awk -F '\t' '$1=="R" && $4==19082 {exit 1}'
cp /etc/agenticos/firewall.json "$dir/before-bad-interface.json"
if firewall allow tcp 19082 --interface 'eth*'; then exit 1; fi
if firewall allow tcp 19082 --interface 'eth+'; then exit 1; fi
cmp "$dir/before-bad-interface.json" /etc/agenticos/firewall.json
touch /check/interface.matched
wait_for test -f /check/interface.matched.ok
firewall replace tcp 19082 "$client" tcp 19082 "$client" --from-interface eth0 --interface wlan-smoke >/dev/null
if [ "$dual" = 1 ]; then
    firewall replace tcp 19083 "$source6" tcp 19083 "$source6" --from-interface eth0 --interface wlan-smoke >/dev/null
fi
firewall restore
touch /check/interface.restricted
wait_for test -f /check/interface.restricted.ok
firewall pause tcp 19082 "$client" --interface wlan-smoke >/dev/null
firewall replace tcp 19082 "$client" tcp 19082 "$client" --from-interface wlan-smoke --interface eth0 | jq -e '
    any(.paused_rules[]; .port == 19082 and .interface == "eth0") and all(.rules[]; .port != 19082)'
firewall resume tcp 19082 "$client" --interface eth0 >/dev/null
if [ "$dual" = 1 ]; then
    firewall replace tcp 19083 "$source6" tcp 19083 "$source6" --from-interface wlan-smoke --interface eth0 >/dev/null
fi
touch /check/interface.restored
wait_for test -f /check/interface.restored.ok
firewall replace tcp 19082 "$client" tcp 19081-19082 "$client" --from-interface eth0 --interface eth0 | jq -e '
    .active and any(.rules[]; .port == 19081 and .port_end == 19082 and .interface == "eth0")'
if [ "$dual" = 1 ]; then
    firewall replace tcp 19083 "$source6" tcp 19083-19084 "$source6" --from-interface eth0 --interface eth0 >/dev/null
fi
firewall allow udp 19623:19624 "$client" --interface eth0 >/dev/null
firewall pause-service ipmi >/dev/null
firewall status --ui-port-ranges | awk -F '\t' '
    $1=="V" && $2=="port-ranges" { capability=1 }
    $1=="R" && $4=="19081-19082" && $7=="eth0" { rule=1 }
    END { exit !(capability && rule) }'
firewall status --ui-interfaces | awk -F '\t' '$1=="R" && $4 ~ /-/ {exit 1}'
cp /etc/agenticos/firewall.json "$dir/before-bad-range.json"
for port in 19082-19081 0-65535 19081-65536 19081-; do
    if firewall allow tcp "$port"; then exit 1; fi
done
cmp "$dir/before-bad-range.json" /etc/agenticos/firewall.json
firewall restore
touch /check/ports.ready
wait_for test -f /check/ports.ready.ok
firewall pause tcp 19081:19082 "$client" --interface eth0 | jq -e '
    any(.paused_rules[]; .port == 19081 and .port_end == 19082) and all(.rules[]; .port_end != 19082)'
firewall replace udp 19623-19624 "$client" udp 19621-19623 "$client" --from-interface eth0 --interface eth0 >/dev/null
touch /check/ports.restricted
wait_for test -f /check/ports.restricted.ok
firewall resume tcp 19081-19082 "$client" --interface eth0 >/dev/null
touch /check/ports.resumed
wait_for test -f /check/ports.resumed.ok
firewall replace tcp 19081-19082 "$client" tcp 19082 "$client" --from-interface eth0 --interface eth0 >/dev/null
if [ "$dual" = 1 ]; then
    firewall replace tcp 19083-19084 "$source6" tcp 19083 "$source6" --from-interface eth0 --interface eth0 >/dev/null
fi
firewall resume-service ipmi >/dev/null
firewall remove udp 19621-19623 "$client" --interface eth0 >/dev/null
firewall replace tcp 19082 "$client" tcp 19082 "$client" --from-interface eth0 >/dev/null
if [ "$dual" = 1 ]; then
    firewall replace tcp 19083 "$source6" tcp 19083 "$source6" --from-interface eth0 >/dev/null
fi
firewall replace tcp 19082 "$client" udp 19086 '198.51.100.25/24' | jq -e '
    .enabled and .active and
    (.rules | any(.service == "manual" and .protocol == "udp" and .port == 19086 and
        .source.address == "198.51.100.0" and .source.prefix == 24))'
gone_port 19082
has_port 19086
cp /etc/agenticos/firewall.json "$dir/before-replace.json"
if firewall replace tcp 19082 "$client" udp 19087; then exit 1; fi
if firewall replace udp 19086 198.51.100.0/24 tcp 19081 192.0.2.9; then exit 1; fi
if firewall replace udp 19086 198.51.100.0/24 tcp 19087 198.51.100.0/33; then exit 1; fi
cmp /etc/agenticos/firewall.json "$dir/before-replace.json"
has_port 19086
gone_port 19087
"$monitor" listener port redfish 19444 >/dev/null
wait_for service_rule redfish 19444
gone_port 19443
"$monitor" listener disable ipmi
"$monitor" listener disable redfish
wait_for service_gone ipmi 19624
wait_for service_gone redfish 19444
kill "$bmc"
wait "$bmc" 2>/dev/null || :
bmc=
if unshare -n true; then
    "$monitor" listener configure redfish "$server" manager server.crt server.key "$client" >/dev/null
    unshare -n sh -ec '
        ip link set lo up
        ip addr add "$1/32" dev lo
        exec "$2" listener serve
    ' sh "$server" "$monitor" >>bmc.log 2>&1 & bmc=$!
    foreign_redfish_ready() {
        "$monitor" listener status redfish | jq -e --arg address "$server:19444" '.state == "listening" and .listening_at == $address' >/dev/null
    }
    wait_for foreign_redfish_ready
    firewall restore
    service_gone redfish 19444
    kill "$bmc"
    wait "$bmc" 2>/dev/null || :
    bmc=
    "$monitor" listener disable redfish
else
    echo '容器無法建立另一個網路命名空間，已跳過跨命名空間的封包規則驗證。'
fi
kill "$sshd"
wait "$sshd" 2>/dev/null || :
sshd=
if $ssh_linked; then wait_for service_gone ssh 19222; fi
if [ -n "$yourdesk" ]; then
    kill "$yourdesk"
    wait "$yourdesk" 2>/dev/null || :
    yourdesk=
    wait_for service_gone yourdesk 47823
fi

# 保留入站鏈和最後的 DROP，模擬規則變更但防護仍顯示啟用。
if [ "$legacy" = iptables-legacy ]; then
    iptables-legacy -I AOS_FIREWALL_INPUT 1 -p tcp --dport 19995 -j RETURN
else
    nft insert rule inet agenticos_firewall input tcp dport 19995 accept
fi
has_port 19995
wait_for gone_port 19995
has_port 19081
unmanaged

if [ "$legacy" = iptables-legacy ]; then
    ip6tables-legacy -F AOS_FIREWALL_INPUT
else
    nft flush chain inet agenticos_firewall input
fi
restored_chain() { firewall status | jq -e '.enabled and .active' >/dev/null && has_port 19081; }
wait_for restored_chain
unmanaged

if [ "$legacy" = iptables-legacy ]; then
    # 預檢成功後讓 IPv6 提交失敗，確認已提交的 IPv4 規則能回復。
    real_restore=$(readlink -f /usr/sbin/ip6tables-legacy-restore)
    mkdir /run/aos-legacy-smoke
    ln -s "$real_restore" /run/aos-legacy-smoke/ip6tables-legacy-restore
    mv /usr/sbin/ip6tables-legacy-restore /run/aos-legacy-smoke/original
    cat > /usr/sbin/ip6tables-legacy-restore <<'SH'
#!/bin/sh
for arg do
    [ "$arg" != --test ] || exec /run/aos-legacy-smoke/ip6tables-legacy-restore "$@"
done
exit 2
SH
    chmod 755 /usr/sbin/ip6tables-legacy-restore
    if firewall disable; then exit 1; fi
    mv -f /run/aos-legacy-smoke/original /usr/sbin/ip6tables-legacy-restore
    firewall status | jq -e '.enabled and .active and .engine == "iptables-legacy"'
    has_port 19081
    unmanaged
fi

firewall allow tcp 19996 192.0.2.9 >/dev/null
firewall allow tcp 19998 192.0.2.9 >/dev/null
firewall pause tcp 19998 192.0.2.9 >/dev/null
firewall replace tcp 19998 192.0.2.9 udp 19997 192.0.2.0/24 | jq -e '
    (.paused_rules | any(.protocol == "udp" and .port == 19997 and .source.prefix == 24))
    and (.rules | all(.port != 19997 and .port != 19998))'
if firewall resume tcp 19998 192.0.2.9; then exit 1; fi
gone_port 19997
gone_port 19998
kill "$watch"
wait "$watch" 2>/dev/null || :
watch=
# 模擬重開機遺失核心規則，由開機入口先套用防護，背景同步程序尚未執行。
if [ "$legacy" = iptables-legacy ]; then
    iptables-legacy -F AOS_FIREWALL_INPUT
    ip6tables-legacy -F AOS_FIREWALL_INPUT
else
    nft delete table inet agenticos_firewall
fi
firewall status | jq -e '.enabled and (.active|not)'
firewall restore
firewall restore
firewall status | jq -e '.enabled and .active'
public_summary | jq -e '.observation == "recent" and .active and .applied_exceptions.manual >= 3'
has_port 19996
gone_port 19997
firewall status | jq -e '.paused_rules | any(.port == 19997 and .source.address == "192.0.2.0")'
firewall remove udp 19997 192.0.2.0/24 | jq -e '(has("paused_rules") | not)'
unmanaged
summary_is_stale() {
    public_summary > /check/aged-summary.json
    jq -e '.observation == "stale" and .observed_ms_ago > 18000 and .active == null and .blocked == null and .applied_exceptions == null' /check/aged-summary.json >/dev/null
}
if ! wait_for summary_is_stale; then cat /check/aged-summary.json; exit 1; fi
# 模擬程序在提交核心規則與更新設定之間中止，並保留既有手動規則。
cp /etc/agenticos/firewall.json "$dir/enabled.json"
jq '.enabled = false | del(.engine)' "$dir/enabled.json" > "$dir/disabled.json"
cp "$dir/disabled.json" /etc/agenticos/firewall.json
if [ "$legacy" = iptables-legacy ]; then
    # 即使其中一個位址族遺失規則，仍應回收另一家的掛鉤。
    ip6tables-legacy -F AOS_FIREWALL_INPUT
fi
table >/dev/null
firewall restore
if table 2>/dev/null; then exit 1; fi
if [ "$legacy" = iptables-legacy ]; then
    if ip6tables-legacy-save -t filter | grep -q '^:AOS_FIREWALL_INPUT '; then exit 1; fi
fi
cmp "$dir/disabled.json" /etc/agenticos/firewall.json
unmanaged
cp "$dir/enabled.json" /etc/agenticos/firewall.json
firewall restore
table >/dev/null
cp "$dir/disabled.json" /etc/agenticos/firewall.json
firewall disable | jq -e '(.enabled|not) and (.active|not)'
public_summary | jq -e '.observation == "recent" and (.enabled|not) and (.active|not) and .applied_exceptions == null and .blocked == null'
summary_path=/run/agenticos-firewall.status
cp "$summary_path" "$dir/summary.saved"
jq '.version = 1 | del(.blocked, .paused_manual_rule_count)' "$dir/summary.saved" > "$summary_path"
public_summary | jq -e '.observation == "recent" and .active == false and .paused_manual_rule_count == null'
install -m644 "$dir/summary.saved" "$summary_path"
chown aos-summary-reader "$summary_path"
public_summary | jq -e '.observation == "unavailable" and .active == null'
rm "$summary_path"
ln -s "$dir/summary.saved" "$summary_path"
public_summary | jq -e '.observation == "unavailable" and .active == null'
rm "$summary_path"
install -m644 "$dir/summary.saved" "$summary_path"
chmod 666 "$summary_path"
public_summary | jq -e '.observation == "unavailable" and .active == null'
chmod 644 "$summary_path"
jq '.network_namespace += 1' "$dir/summary.saved" > "$summary_path"
public_summary | jq -e '.observation == "unavailable" and .active == null'
install -m644 "$dir/summary.saved" "$summary_path"
if table 2>/dev/null; then exit 1; fi
unmanaged
if [ "$legacy" = nftables ]; then
    # 舊版入站鏈即使沒有終止規則，核心依然採用預設拒絕。
    nft add table inet agenticos_firewall
    nft 'add chain inet agenticos_firewall input { type filter hook input priority filter; policy drop; }'
    firewall status | jq -e '(.enabled|not) and (.active|not)'
    firewall restore
    if table 2>/dev/null; then exit 1; fi

    # 新版留有表格註記，即使入站鏈遺失，停用時也能回收至乾淨狀態。
    cp "$dir/enabled.json" /etc/agenticos/firewall.json
    firewall restore
    has 'comment "agenticos-firewall"'
    nft flush chain inet agenticos_firewall input
    nft delete chain inet agenticos_firewall input
    cp "$dir/disabled.json" /etc/agenticos/firewall.json
    firewall disable | jq -e '(.enabled|not) and (.active|not)'
    if table 2>/dev/null; then exit 1; fi

    # 同名但沒有入站政策或所有權註記的表格不屬於這次清理。
    nft add table inet agenticos_firewall
    nft add chain inet agenticos_firewall smoke_unmanaged
    firewall restore
    has 'chain smoke_unmanaged'
    nft delete table inet agenticos_firewall
    unmanaged
    echo 'nftables 舊版入站政策及新版表格的停用復原測試通過。'
fi
echo '防火牆封包過濾、服務連動、CIDR、連接埠更新與關閉測試通過。'
echo '一般帳號防火牆摘要、時效和檔案來源驗證通過。'
echo '入站鏈遭插入規則或清空後會自動還原，其他防火牆規則保留。'
echo '手動規則可暫停、恢復與編輯，並在開機載入後保留暫停狀態。'
