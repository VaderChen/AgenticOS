"""以真實桌面通道驗證語系偏好、輸入法代碼與鎖定限制。"""
import json
import os
import socket
import subprocess
import sys

cli, desktop = sys.argv[1:]


def run(*args, success=True):
    result = subprocess.run([cli, "--language-settings", *args], capture_output=True,
                            text=True, timeout=4)
    assert (result.returncode == 0) == success, (args, result.stderr)
    return result.stdout


def check(locale, method):
    data = json.loads(run("--json"))
    assert data["system_language"] == locale, data
    assert data["input_method"]["id"] == method, data


def rejected(request):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as channel:
        channel.settimeout(3)
        channel.connect(f"\0agenticos-open-v1-{os.getuid()}")
        channel.sendall(request)
        channel.shutdown(socket.SHUT_WR)
        assert channel.recv(1) == b"\x04"


for mode in ("serve", "locked"):
    with subprocess.Popen([desktop, mode], stdout=subprocess.PIPE) as server:
        try:
            assert server.stdout.readline() == b"ready\n"
            if mode == "locked":
                run("--json", success=False)
                run("set-input", "abc", success=False)
                rejected(b"L\tinput\tabc")
                continue
            methods = json.loads(run("--json"))["available_input_methods"]
            assert len(set(methods)) == len(methods) == 6
            choices = {"en": "abc", "ja": "japanese-romaji", "ko": "korean-romaja",
                       "zh-TW": "smart-zhuyin"}
            for language, preferred in choices.items():
                run("set", language)
                for item in methods:
                    run("set-input", item)
                    check(language, item)
                run("set-input", preferred)
            run("set-input", "unknown", success=False)
            for invalid in (b"", b"abc\0", b"abc\tja", b"unknown"):
                rejected(b"L\tinput\t" + invalid)
            check("zh-TW", "smart-zhuyin")
            for language, preferred in choices.items():
                run("set", language)
                check(language, preferred)
        finally:
            server.terminate()
print("四語、六種輸入法、切換還原、無效要求與鎖定限制通過")
