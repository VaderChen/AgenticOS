"""對照 CLI、MCP、桌面 Agent 與本機目錄的百分比試算。"""
import json,subprocess,sys

exe=sys.argv[1]
def run(*args,stdin=""):
    return subprocess.check_output([exe,*args],input=stdin,text=True,timeout=15)

def check(mode,a,b,digits,value):
    data=json.dumps(dict(mode=mode,a=a,b=b,digits=digits))
    result=json.loads(run("--percentage","-",stdin=data))
    assert result==dict(mode=mode,value=value,digits=digits,unit="%" if mode in ("share","change") else ""),result
    return data,result

check("share","42","120",2,"35.00")
check("share","1","3",4,"33.3333")
check("change","200","199",0,"-1")
check("change","999999999999","999999999998",2,"0.00")
check("adjust","1.005","0",2,"1.01")
check("adjust","100","-100",2,"0.00")
check("reverse","0.0001","-99.9999",4,"100.0000")
check("adjust","999999999999.9999","999999999999.9999",4,"10000000000999997999999.9999")
data,expected=check("reverse","960","-20",2,"1200.00")
for mode,a,b in [("share","1","0"),("change","0","1"),("adjust","5","-101"),("reverse","1","-100"),("share","1.00001","5"),("share","1e4","2"),("other","1","2")]:
    bad=json.dumps(dict(mode=mode,a=a,b=b))
    assert subprocess.run([exe,"--percentage",bad],capture_output=True,timeout=5).returncode
tool="percentage_calc"
args={"request":data}
assert json.loads(run("--local-tool",tool,json.dumps(args)))==expected
for q in ("app:office.percentage","app:百分比試算","app:Percentage Calculator","反推原價"):
    assert json.loads(run("--find-tools",q,"--json"))["matches"][0]["tool"]["name"]==tool,q
for opts in [("--allow",tool),("--allow",tool,"--defer-tools"),("--desktop-agent",)]:
    call=dict(name=tool,arguments=args)
    if "--defer-tools" in opts:call=dict(name="agenticos.call",arguments=call)
    messages=[dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
              dict(method="notifications/initialized"),dict(id=2,method="tools/call",params=call)]
    wire="".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in messages)
    result=json.loads(run("--mcp",*opts,stdin=wire).splitlines()[-1])
    assert result["result"]["structuredContent"]==expected,result
pkg=next(a for a in json.loads(run("--bundled-apps-json")) if a["id"]=="office.percentage")
assert json.loads(pkg["package"])["view"]["type"]=="web"
print("百分比試算 CLI、搜尋、直接及延遲 MCP、桌面 Agent、套件均通過")
