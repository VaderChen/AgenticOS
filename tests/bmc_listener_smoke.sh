#!/bin/sh
# 在全新的 Linux 測試容器驗證本機 BMC 服務，不改動容器外的系統設定。
set -eu
monitor=$(realpath "${1:?請指定 agenticos-monitor 執行檔}")
[ -f /.dockerenv ] || [ -f /run/.containerenv ]
test ! -e /run/openrc/softlevel && test ! -e /etc/agenticos
umask 077
mkdir /etc/agenticos
chmod 755 /etc/agenticos
dir=$(mktemp -d)
listener=
blocker=
cleanup() {
  if [ -n "$listener" ]; then kill "$listener" 2>/dev/null || :; wait "$listener" 2>/dev/null || :; fi
  if [ -n "$blocker" ]; then kill "$blocker" 2>/dev/null || :; wait "$blocker" 2>/dev/null || :; fi
  rm -rf "$dir" /etc/agenticos
}
trap cleanup EXIT
cd "$dir"
addgroup -S agenticos-bmc-ipmi
adduser -S -D -H -G agenticos-bmc-ipmi -s /sbin/nologin agenticos-bmc-ipmi
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 \
  -subj '/CN=AgenticOS Test CA' -addext basicConstraints=critical,CA:TRUE -keyout ca.key -out ca.crt 2>/dev/null
openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -subj /CN=bmc.test -keyout server.key -out server.csr 2>/dev/null
printf '%s\n' 'basicConstraints=critical,CA:FALSE' 'extendedKeyUsage=serverAuth' \
    'subjectAltName=DNS:bmc.test,IP:127.0.0.2' > server.ext
openssl x509 -req -CA ca.crt -CAkey ca.key -CAcreateserial -days 1 -in server.csr \
    -extfile server.ext -out server.crt 2>/dev/null
test "$("$monitor" listener port ipmi)" = 623
test "$("$monitor" listener port redfish)" = 443
test "$("$monitor" listener port ipmi 19624)" = 19624
test "$("$monitor" listener port redfish 19443)" = 19443
if "$monitor" listener port redfish 65536; then exit 1; fi
if "$monitor" listener configure ipmi 0.0.0.0 reader 127.0.0.1; then exit 1; fi
ipmi_password=$("$monitor" listener configure ipmi 127.0.0.2 reader 127.0.0.1)
redfish_password=$("$monitor" listener configure redfish 127.0.0.2 manager server.crt server.key 127.0.0.1)
"$monitor" listener status ipmi > ipmi-status
"$monitor" listener status redfish > redfish-status
if grep -Fq "$ipmi_password" ipmi-status || grep -Fq "$redfish_password" redfish-status ||
    grep -Fq 'PRIVATE KEY' redfish-status; then exit 1; fi
"$monitor" listener serve >listener.log 2>&1 &
listener=$!
fetch() {
  port=$1
  path=$2
  shift 2
  curl --silent --fail --connect-timeout 1 --max-time 2 --noproxy '*' \
    --cacert "$dir/ca.crt" --resolve "bmc.test:$port:127.0.0.2" "$@" "https://bmc.test:$port$path"
}
ready() {
  for n in 1 2 3 4 5 6 7 8; do
    kill -0 "$listener"
    if fetch "$1" /redfish/v1/ | grep -q '"AgenticOS Redfish"'; then return 0; fi
    sleep 1
  done
  cat listener.log
  return 1
}
ipmi() {
  port=$1
  shift
  IPMI_PASSWORD=$ipmi_password ipmitool -I lanplus -C 3 -L USER -E -U reader -H 127.0.0.2 -p "$port" -R 1 -N 1 "$@"
}
ready 19443
ready_scope() {
  for n in 1 2 3 4 5 6 7 8; do
    if "$monitor" listener status |
        jq -e 'all(.[]; .state == "listening" and .listening_at != null and
          .scope == {bind:"127.0.0.2",allowed_sources:["127.0.0.1"]})' >/dev/null; then
      return 0
    fi
    sleep 1
  done
  "$monitor" listener status >&2
  cat listener.log >&2
  return 1
}
ready_scope
su -s /bin/sh agenticos-bmc-ipmi -c "$monitor listener status redfish" |
  jq -e '.state == "listening" and .configured and .profile == null and
    .scope == {bind:"127.0.0.2",allowed_sources:["127.0.0.1"]}'
if grep -Fq "$ipmi_password" /run/agenticos-bmc/ipmi.scope ||
    grep -E -q 'PRIVATE KEY|manager' /run/agenticos-bmc/redfish.scope; then exit 1; fi
if fetch 19443 /redfish/v1/ --interface 127.0.0.3; then exit 1; fi
if fetch 19443 /redfish/v1/Systems/Local; then exit 1; fi
if fetch 19443 /redfish/v1/Systems/Local --user manager:wrong; then exit 1; fi
if curl --silent --fail --max-time 2 --noproxy '*' --cacert ca.crt \
    --resolve wrong.test:19443:127.0.0.2 https://wrong.test:19443/redfish/v1/; then exit 1; fi
fetch 19443 /redfish/v1/Systems/Local --user "manager:$redfish_password" > host.json
jq -e --arg host "$(cat /proc/sys/kernel/hostname)" '.HostName == $host and .PowerState == "On" and .MemorySummary.TotalSystemMemoryGiB > 0' host.json
fetch 19443 /redfish/v1/SessionService/Sessions -D session.headers \
    -H 'Content-Type: application/json' --data "$(jq -cn --arg pass "$redfish_password" '{UserName:"manager",Password:$pass}')" > session.json
token=$(awk 'tolower($1) == "x-auth-token:" {gsub("\r","",$2); print $2}' session.headers)
session=$(jq -r '."@odata.id"' session.json)
test -n "$token"
fetch 19443 /redfish/v1/Systems/Local -H "X-Auth-Token: $token" >/dev/null
fetch 19443 "$session" -X DELETE -H "X-Auth-Token: $token"
if fetch 19443 /redfish/v1/Systems/Local -H "X-Auth-Token: $token"; then exit 1; fi
if fetch 19443 /redfish/v1/Systems/Local/Actions/ComputerSystem.Reset --user "manager:$redfish_password" \
    -H 'Content-Type: application/json' --data '{"ResetType":"GracefulRestart"}'; then exit 1; fi
if [ -r /sys/class/thermal/thermal_zone0/temp ] &&
   [ "$(cat /sys/class/thermal/thermal_zone0/type)" = "fixture-thermal" ]; then
  fetch 19443 /redfish/v1/Chassis/Local/Sensors/thermal-0 --user "manager:$redfish_password" | jq -e '.Reading == 42'
  export XDG_CONFIG_HOME="$dir/config"
  printf '%s\n' "$redfish_password" | "$monitor" add redfish local-test https://127.0.0.2:19443 manager --ca ca.crt
  "$monitor" read local-test --json | jq -e 'any(.[]; .label == "fixture-thermal" and (.value | tonumber) == 42)'
  for n in 1 2 3 4 5; do
    if ipmi 19624 sensor get fixture-thermal > reading.log 2> ipmi.err; then break; fi
    sleep 1
  done
  grep -E 'Sensor Reading[[:space:]]*:[[:space:]]*42(\.0+)?[[:space:]].*degrees C' reading.log ||
    { cat listener.log ipmi.err reading.log; exit 1; }
fi
ipmi 19624 mc info | grep -F 'IPMI Version'
ipmi 19624 chassis power status | grep -F 'Chassis Power is on'
if IPMI_PASSWORD=$ipmi_password ipmitool -I lanplus -C 0 -L USER -E -U reader -H 127.0.0.2 -p 19624 -R 1 -N 1 mc info; then exit 1; fi
if IPMI_PASSWORD=wrong ipmitool -I lanplus -C 3 -L USER -E -U reader -H 127.0.0.2 -p 19624 -R 1 -N 1 mc info; then exit 1; fi
test "$("$monitor" listener port redfish 19444)" = 19444
test "$("$monitor" listener port ipmi 19625)" = 19625
ready 19444
sleep 2
if fetch 19443 /redfish/v1/; then exit 1; fi
if ipmi 19624 mc info; then exit 1; fi
ipmi 19625 mc info | grep -F 'IPMI Version'
openssl s_server -accept 127.0.0.2:19446 -cert server.crt -key server.key -quiet </dev/null >/dev/null 2>&1 &
blocker=$!
sleep 1
kill -0 "$blocker"
"$monitor" listener port redfish 19446 >/dev/null
sleep 2
"$monitor" listener status redfish |
  jq -e '.state == "address_in_use" and .port == 19446 and .listening_at == null and .scope.bind == "127.0.0.2"'
kill "$blocker"
wait "$blocker" 2>/dev/null || :
blocker=
ready 19446
"$monitor" listener status redfish | jq -e '.state == "listening" and .listening_at == "127.0.0.2:19446"'
"$monitor" listener port redfish 19444 >/dev/null
ready 19444
touch /etc/agenticos/redfish.disabled /etc/agenticos/ipmi.disabled
sleep 2
"$monitor" listener status | jq -e 'all(.[]; .state == "disabled" and .scope == null)'
test ! -e /run/agenticos-bmc/ipmi.scope
test ! -e /run/agenticos-bmc/redfish.scope
if fetch 19444 /redfish/v1/ || ipmi 19625 mc info; then exit 1; fi
rm /etc/agenticos/redfish.disabled /etc/agenticos/ipmi.disabled
ready 19444
sleep 2
ipmi 19625 mc info | grep -F 'IPMI Version'
kill "$listener"
wait "$listener" 2>/dev/null || :
listener=
"$monitor" listener status redfish |
  jq -e '.state == "unavailable" and .configured and .listening_at == null and .scope == null'
"$monitor" listener serve >>listener.log 2>&1 &
listener=$!
ready 19444
"$monitor" listener disable redfish
"$monitor" listener disable ipmi
sleep 2
if fetch 19444 /redfish/v1/ || ipmi 19625 mc info; then exit 1; fi
printf '%s\n' '本機 HTTPS、RMCP+、存取限制、連接埠變更及開關測試通過。'
