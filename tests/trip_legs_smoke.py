"""分段里程在 CLI、本機工具、預檢與兩種 MCP 模式應一致。"""
from decimal import Decimal
import json
import subprocess
import sys

def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], input=data, text=True, timeout=15)

def quote(km):
    return json.loads(run("--trip-cost", "-", data=json.dumps(dict(req, km=km))))

req = dict(km="12.5 + 8＋3.2", round_trip=True, people=3, parking="7.25",
           vehicle=dict(unit="km_per_kwh", rate="6", price="4.55", charging_loss_pct="10",
                        rental=dict(days=2, daily="800", km_per_day="20", excess_per_km="3.5")))
expected = quote("23.700")
assert expected["distance_km"] == "47.400"
assert expected["vehicle"]["rental"]["excess_km"] == "7.400"
expected["route"] = dict(legs_km=["12.500", "8.000", "3.200"], one_way_km="23.700", round_trip=True)
assert quote(req["km"]) == expected
for n in (31, 32):
    assert quote("+".join(["0.001"]*n))["distance_km"] == f"0.{2*n:03d}"
for km in ("", "1++2", "1＋", "+2", "1+0", "1+-2", "1+2.0001", "999999999+1", "1+"*32+"1", None):
    bad = dict(req, km=km) if km is not None else dict(req, odometer=dict(start="0", end="1"))
    proc = subprocess.run([sys.argv[1], "--trip-cost", "-"], input=json.dumps(bad), text=True,
                          capture_output=True, timeout=10)
    assert proc.returncode and not proc.stdout, km
req["transit"] = dict(fare="95",transfer="10.01")
expected["transit"] = dict(tickets="285.00",transfer="10.01",total="295.01",
    shares=[dict(count=2,amount="98.34"),dict(count=1,amount="98.33")],
    best_car="vehicle",cheaper="transit",difference=str(Decimal(expected["vehicle"]["total"])-Decimal("295.01")))
assert quote(req["km"]) == expected
def check_transit(**transit):
    trial = dict(req, compare=dict(unit="km_per_l",rate="1",price="0"), transit=transit)
    return subprocess.run([sys.argv[1],"--trip-cost","-"],input=json.dumps(trial),text=True,capture_output=True,timeout=10)

for transit in ({}, {"fare":"-1"}, {"fare":"0.011"}, {"fare":"0","transfer":"-1"}, {"fare":"0","extra":1}):
    invalid = check_transit(**transit)
    assert invalid.returncode and not invalid.stdout
for fare,fee,cheaper,delta in [("0","0","transit","7.25"),("2","1.25","tie","0.00"),("5","1","compare","8.75")]:
    cost = json.loads(check_transit(fare=fare,transfer=fee).stdout)["transit"]
    assert cost["best_car"]=="compare" and cost["cheaper"]==cheaper and cost["difference"]==delta
assert json.loads(check_transit(fare="0").stdout)["transit"]["total"]=="0.00"
name = "trip_cost"
call = dict(name=name, arguments=dict(request=json.dumps(req)))
assert json.loads(run("--local-tool", name, json.dumps(call["arguments"]))) == expected
assert any(m["tool"]["name"] == name for m in json.loads(run("--find-tools", "分段里程", "--json"))["matches"])
plan = dict(check_values=True, calls=[call])
checked = json.loads(run("--local-tool", "--check-batch", "--allow", name, data=json.dumps(plan)))
assert checked["results"][0]["value_check"]["status"] == "valid"
for deferred in (False, True):
    msgs = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),
            dict(id=2, method="tools/call", params=dict(name="agenticos.call", arguments=call) if deferred else call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in msgs)
    result = run("--mcp", "--allow", name, *(["--defer-tools"] if deferred else []), data=wire)
    assert json.loads(result.splitlines()[-1])["result"]["structuredContent"] == expected
print("大眾運輸比價、分段里程、來回、租車超額、充電、分攤、預檢及兩種 MCP 模式通過")
