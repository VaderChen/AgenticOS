"""僅使用後端自行建立的虛擬終端，不連接實體串列埠。"""
import json, subprocess, sys, time
exe = sys.argv[1]
def run(*args, stdin=""):
    return subprocess.check_output([exe,*args],input=stdin,text=True,timeout=10)
expected={"passed":True,"port":"loopback","sent":256,"received":256}
assert json.loads(run("--uart","selftest"))==expected
assert json.loads(run("--uart","session",stdin='{"op":"selftest"}\n'))==expected
ports=json.loads(run("--uart","list"))
assert [d["port"] for d in ports["devices"]] == ports["ports"][:128]
assert ports["details_truncated"] == (len(ports["ports"])>128)
for device in ports["devices"]:
    assert device["access"] in {"read_write", "denied", "unknown"}
    if usb := device["usb"]:
        assert set(usb) == {"vid","pid","product"}
        assert all(len(usb[key]) == 4 and int(usb[key],16) >= 0 for key in ("vid","pid"))
        assert len(usb["product"]) <= 48
assert "uart_ports" in run("--find-tools","app:development.uart")
msgs=[dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
      dict(method="notifications/initialized"),
      dict(id=2,method="tools/call",params=dict(name="uart_ports",arguments={}))]
wire="".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in msgs)
assert json.loads(run("--mcp","--allow","uart_ports",stdin=wire).splitlines()[-1])["result"]["structuredContent"]==ports
test_wire=wire.replace("uart_ports","uart_selftest")
assert json.loads(run("--mcp","--allow","uart_selftest",stdin=test_wire).splitlines()[-1])["result"]["structuredContent"]==expected
refused=json.loads(run("--mcp","--allow","uart_ports",stdin=test_wire).splitlines()[-1])
assert "error" in refused or refused["result"].get("isError")
with subprocess.Popen([exe,"--uart","session"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True) as proc:
    def rpc(op,**params):
        proc.stdin.write(json.dumps(dict(op=op,**params))+"\n")
        proc.stdin.flush()
        return json.loads(proc.stdout.readline())
    config=dict(port="loopback",baud=115200,bits=8,stop=1,flow="none",parity="none")
    assert rpc("list")==ports
    for bad in [dict(port="/dev/tty"),dict(port="../ttyUSB0"),dict(port="tty0"),dict(baud=123),dict(bits=9),dict(stop=0),dict(parity="bad"),dict(flow="bad")]:
        assert rpc("open",**{**config,**bad})["error"]=="invalid"
    for baud in (9600,115200,921600):
        config["baud"]=baud
        assert rpc("open",**config)=={"open":"loopback"}
        assert rpc("open",**config)["error"]=="busy"
        for bad in ("GG","0","","AA"*4097):
            assert rpc("write",hex=bad)["error"]=="invalid"
        for data in [b"hello\r\n","測試".encode(),bytes(range(256))*16]:
            written=rpc("write",hex=data.hex())["sent"]
            assert written==len(data)
            got=b""
            for _ in range(30):
                r=rpc("read")
                got+=bytes.fromhex(r["hex"])
                if got==data:break
                time.sleep(.002)
            assert got==data,(len(data),len(got))
        assert rpc("close")["closed"]
        assert rpc("read")["error"]=="disconnected"
    proc.stdin.close()
    assert proc.wait(timeout=3)==0
print("UART 裝置查詢、MCP、虛擬終端、二進位與中文收發、錯誤及重連通過")
