#!/bin/sh
# 在 Linux 回送介面啟動 OpenIPMI，讀回固定溫度。需要 ipmi_sim、sdrcomp 和 IPMItool。
set -eu
monitor=${1:-agenticos-monitor}
port=${AGENTICOS_IPMI_TEST_PORT:-19623}
dir=$(mktemp -d)
sim=''
trap 'if [ -n "$sim" ]; then kill "$sim" 2>/dev/null || :; wait "$sim" 2>/dev/null || :; fi; rm -rf "$dir"' EXIT
umask 077
mkdir -p "$dir/state/ipmi_sim/agenticos-qa"
password=$(od -An -N8 -tx1 /dev/urandom | tr -d ' \n')
cat >"$dir/lan.conf" <<CONFIG
name "agenticos-qa"
set_working_mc 0x20
startlan 1
  addr 127.0.0.1 $port
  priv_limit user
  guid 51e8352b51db49fa9bbfc1990e93511e
endlan
serial 15 127.0.0.1 $((port+1)) codec VM
user 2 true "reader" "$password" user 4 none
CONFIG
cat >"$dir/board.emu" <<CONFIG
mc_setbmc 0x20
mc_add 0x20 0 no-device-sdrs 0x23 1 0 0x9f 0x1291 0xf02 persist_sdr
sensor_add 0x20 0 1 0x01 0x01 poll 200 file "$dir/inlet"
sensor_set_threshold 0x20 0 1 settable 111111 80 60 45 0 5 10
sensor_set_event_support 0x20 0 1 enable scanning per-state 000111111000000 000111111000000 000111111000000 000111111000000
mc_enable 0x20
sensor_set_value 0x20 0 1 30 0
CONFIG
cat >"$dir/inlet.sdr" <<'SDR'
sdr type 1
 sensor_owner_id 0x20
 sensor_owner_lun 0
 channel_number 0
 sensor_number 1
 entity_id system_board
 entity_instance 1
 sensor_type Temperature
 init_scanning true
 init_sensor_type true
 default_sensor_scan_on true
 sensor_threshold_access readable
 lnr_thrsh_readable true
 lc_thrsh_readable true
 lnc_thrsh_readable true
 unc_thrsh_readable true
 uc_thrsh_readable true
 unr_thrsh_readable true
 event_reading_type_code 1
 analog_data_format unsigned
 base_unit degrees_C
 linearization linear
 m 1
 b 0
 r_exp 0
 b_exp 0
 id_string "Inlet"
endsdr
SDR
echo 30 >"$dir/inlet"
sdrcomp -o "$dir/state/ipmi_sim/agenticos-qa/sdr.20.main" "$dir/inlet.sdr"
ipmi_sim -n -c "$dir/lan.conf" -f "$dir/board.emu" -s "$dir/state" >"$dir/simulator.log" 2>&1 &
sim=$!
export XDG_CONFIG_HOME="$dir/account"
printf '%s\n' "$password" | "$monitor" add ipmi fixture "127.0.0.1:$port" reader --cipher 3
i=0
while [ "$i" -lt 8 ];do
    kill -0 "$sim" || { cat "$dir/simulator.log"; exit 1; }
    if "$monitor" read fixture --json >"$dir/readings" 2>"$dir/error" && grep -Fq '"label":"Inlet","value":"30.000","unit":"degrees C"' "$dir/readings";then
        grep -Fq '"health":"ok"' "$dir/readings"
        grep -Fq '"lower_fatal":0.0' "$dir/readings"
        grep -Fq '"upper_critical":60.0' "$dir/readings"
        "$monitor" inventory fixture --json >"$dir/inventory"
        grep -Fq '"label":"Firmware Revision"' "$dir/inventory"
        grep -Fq '"label":"IPMI Version"' "$dir/inventory"
        "$monitor" bmc fixture power --json >"$dir/power"
        grep -Fq '"state":' "$dir/power"
        "$monitor" bmc fixture firmware --json >"$dir/firmware"
        grep -Fq 'Firmware Revision' "$dir/firmware"
        "$monitor" bmc agent-read fixture sensors 0 >"$dir/agent-sensors"
        grep -Fq '"label":"Inlet"' "$dir/agent-sensors"
        grep -Fq '"value":"30.000"' "$dir/agent-sensors"
        "$monitor" bmc agent-read fixture power 0 >"$dir/agent-power"
        grep -Fq '"state":' "$dir/agent-power"
        if grep -Fq "$password" "$dir/agent-sensors" "$dir/agent-power"; then exit 1; fi
        "$monitor" bmc fixture power --ui-events >"$dir/ui-power"
        grep -Fq 'Chassis Power is' "$dir/ui-power"
        grep -Fq 'BEGIN' "$dir/ui-power"
        grep -Fxq 'END' "$dir/ui-power"
        "$monitor" read fixture --ui-events >"$dir/events"
        awk -F '\t' '$1=="BEGIN"{open=1} $1=="R" && open && $3=="sensor" && $5+0==30 {seen=1} $1=="END"{done=1;open=0} END{exit !(seen && done)}' "$dir/events"
        cat "$dir/readings" "$dir/inventory"
        echo 'IPMI RMCP+ 讀回 30 °C、告警門檻、韌體及電源狀態'
        exit 0
    fi
    i=$((i+1)); sleep 1
done
cat "$dir/readings" "$dir/error" "$dir/simulator.log" >&2
exit 1
