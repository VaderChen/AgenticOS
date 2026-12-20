"""限隔離 Linux 測試客體。用相同帳號的臨時桌面通道驗證送出、分支、追蹤與中途失敗。"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import uuid
from pathlib import Path

binary = sys.argv[1]
if sys.platform != "linux" or not os.getuid() or os.environ.get("AOS_REPLY_CONTROL_IPC") != "1":
    sys.exit("請在隔離的非 root Linux 測試帳號設定 AOS_REPLY_CONTROL_IPC=1 執行")

with tempfile.TemporaryDirectory() as temp, socket.socket(socket.AF_UNIX) as desktop:
    # 先取得位址再啟動 CLI，遇到既有桌面即停止。
    desktop.bind("\0agenticos-open-v1-" + str(os.getuid()))
    desktop.listen(2)
    desktop.settimeout(8)
    file = Path(temp) / "format.json"
    schema = dict(type="object", required=["值"], properties={"值": dict(type="integer", minimum=1)})
    flags = ["--output-schema", str(file)]
    prompt = "回傳計算結果"
    for raw, extra in [('{"$ref":"x"}', ["--wait", "3"]), ('{"type":true}', ["--wait", "3"]),
                       ('true', []), ('true', ["--wait", "3", *flags]),
                       (json.dumps(dict(description="x"*2048)), ["--wait", "3"])]:
        file.write_text(raw)
        p = subprocess.run([binary, "--reply-send", "--new", "--stdin", *flags, *extra],
                           input=prompt, text=True, capture_output=True, timeout=4)
        assert p.returncode and not p.stdout
    native_flags = ["--native-output-schema", str(file)]
    for raw, extra in [('true', ["--wait", "3"]), ('{}', []), ('{}', ["--wait", "3", *flags]),
                       ('{}', ["--wait", "3", *native_flags]), ('{"type":"wrong"}', ["--wait", "3"]),
                       (json.dumps(dict(description="x"*2048)), ["--wait", "3"])]:
        file.write_text(raw)
        p = subprocess.run([binary, "--reply-send", "--new", "--stdin", *native_flags, *extra],
                           input=prompt, text=True, capture_output=True, timeout=4)
        assert p.returncode and not p.stdout
    file.write_text(json.dumps(schema))
    for options in (["--wait","3","-o",str(file)], ["-o",str(Path(temp)/"unconfirmed")],
                    ["--wait","3","-o",str(Path(temp)/"a"),"--output-last-message",str(Path(temp)/"b")]):
        p = subprocess.run([binary,"--reply-send","--new","--stdin",*options],input=prompt,text=True,
                           capture_output=True,timeout=4)
        assert p.returncode and not p.stdout
    assert json.loads(file.read_text()) == schema
    cases = [
        (["--reply-send", "--new", "--stdin", "--effort", "low"], "completed", '{"值":42}', False),
        (["--provider-manager", "send", "demo", "--stdin"], "completed", '{"值":42}', True),
        (["--reply-send", "--fork", "demo", "--at", "2", "--stdin"], "completed", '{"值":42}', True),
        (["--reply-send", "demo", "--stdin"], "completed", '{"值":0,"data":"PRIVATE"}', True),
        (["--reply-send", "demo", "--stdin"], "completed", 'PRIVATE', False),
        (["--reply-send", "demo", "--stdin"], "interrupted", '{"值":42}', False),
        (["--reply-follow"], "completed", '{"值":42}', False),
    ]
    for status, expected in [(b"unsupported-schema", "不支援原生"), (b"u", "尚未確認")]:
        child = subprocess.Popen([binary, "--reply-send", "--new", "--stdin", "--wait", "3", *native_flags],
                                 text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        child.stdin.write(prompt)
        child.stdin.close()
        child.stdin = None
        with desktop.accept()[0] as conn:
            assert conn.makefile("rb").read().startswith(b"Pstart-schema-reply")
            conn.sendall(status)
        stdout, stderr = child.communicate(timeout=6)
        assert child.returncode and not stdout and expected in stderr, stderr
    modes = [(False, case) for case in cases]
    modes += [(True, case) for case in cases if case[0] != ["--reply-follow"]]
    for native, (cmd, state, text, structured) in modes:
        file.write_text(json.dumps(schema))
        run = str(uuid.uuid4())
        follow = cmd == ["--reply-follow"]
        options = [run, "--thread", "demo", "--timeout", "3"] if follow else ["--wait", "3"]
        output = Path(temp) / (run+".json")
        options += ["--output-last-message" if structured else "-o",str(output)]
        child = subprocess.Popen([binary,*cmd,*options,*(native_flags if native else flags),*(["--json"] if structured else [])],
                                 text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        child.stdin.write("" if follow else prompt)
        child.stdin.close()
        child.stdin = None
        thread = "demo"
        if not follow:
            with desktop.accept()[0] as conn:
                request = conn.makefile("rb").read().decode()
                thread = request.split("\t")[1]
                assert str(output) not in request
                if native:
                    kind, target, spec, body = request.split("\t", 3)
                    assert kind == "Pstart-schema-reply" and json.loads(spec) == schema
                    if "--fork" in cmd:
                        assert body == "start-fork-reply\tdemo\t2\t"+prompt
                    elif "--effort" in cmd:
                        assert body == "start-effort-reply\tstart-new-reply\tlow\t"+prompt
                    else:
                        assert target == "demo" and body == "start-reply\t"+prompt
                    file.write_text('{"type":"null"}')
                else:
                    assert request.startswith(("Pstart-effort-reply", "Pstart-reply", "Pstart-fork-reply")), request[:25]
                    assert prompt in request and json.loads(request.splitlines()[-1]) == schema
                conn.sendall(f"s\t{thread}\t{run}".encode())
        with desktop.accept()[0] as conn:
            assert conn.makefile("rb").read().decode() == f"Yfollow\t{run}\t{thread}\t3"
            assert not output.exists()
            for kind in ["reply.started","reply.preview","reply.finished"]:
                event = dict(type=kind, thread_id=thread, run_id=run, state=state,
                             text=text if kind == "reply.finished" else "PRIVATE")
                conn.sendall((json.dumps(event)+"\n").encode())
        stdout, stderr = child.communicate(timeout=6)
        success = state == "completed" and text == '{"值":42}'
        assert (child.returncode == 0) == success and "PRIVATE" not in stdout+stderr
        assert output.exists() == success
        if success:
            assert json.loads(output.read_bytes()) == {"值":42}
            assert not output.stat().st_mode & 0o077
        if structured:
            events = [json.loads(line) for line in stdout.splitlines()]
            assert [e["type"] for e in events] == ["reply.accepted","reply.started",
                                                   "reply.finished" if success else "reply.invalid_output"]
            assert all("text" not in e for e in events)
            if success:
                assert events[-1]["output"] == {"值":42}
        else:
            assert json.loads(stdout) == {"值":42} if success else not stdout
    for state, collide in [("completed", False), ("interrupted", False), ("completed", True)]:
        run=str(uuid.uuid4())
        output=Path(temp)/(run+".txt")
        child=subprocess.Popen([binary,"--reply-follow",run,"--thread","demo","--timeout","3",
                                "--json","-o",str(output)],text=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        with desktop.accept()[0] as conn:
            assert conn.makefile("rb").read().decode() == f"Yfollow\t{run}\tdemo\t3"
            assert not output.exists()
            if collide:
                output.write_text("保留")
            text="僅保存完成的文字。\n含第二行。"
            for event,content in [("reply.preview","預覽"),("reply.finished",text)]:
                conn.sendall((json.dumps(dict(type=event,thread_id="demo",run_id=run,state=state,text=content))+"\n").encode())
        stdout,stderr=child.communicate(timeout=6)
        assert (child.returncode==0)==(state=="completed" and not collide)
        if collide:
            assert "reply.finished" not in stdout and output.read_text()=="保留"
        elif state=="completed":
            assert output.read_text()==text and "reply.finished" in stdout
        else:
            assert not output.exists()
        assert not list(Path(temp).glob(".agenticos-reply-*"))
print("最終文字和驗證後的 JSON 另存、不可覆蓋、無效提問、失敗不留檔案均通過")
print("實際 CLI 與模擬桌面通道的一般及原生規格送出、對話分支、驗證、失敗與恢復追蹤通過")
