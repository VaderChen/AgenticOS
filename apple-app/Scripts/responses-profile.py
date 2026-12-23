"""以相同的本機 HTTP 回覆檢查模型清單及 Responses 的輸出、時間與程序峰值。"""
import argparse
import csv
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import platform
import re
import statistics
import subprocess
import tempfile
import threading


APP = Path(__file__).resolve().parents[1]
SOURCES = ("AppleDisplayTools", "Conversation", "ResponsesClient", "ProviderModels",
           "LinuxRuntime", "LocalModels", "LocalInference", "NeuralEngineInference")


def build(app, framework, target):
    sources = [app / "Sources" / f"{name}.swift" for name in SOURCES]
    subprocess.run(["xcrun", "--sdk", "macosx", "swiftc", "-swift-version", "5", "-O",
                    "-target", platform.machine() + "-apple-macos14.0", "-F", framework,
                    "-framework", "llama", "-Xlinker", "-rpath", "-Xlinker", framework,
                    "-parse-as-library", *sources, Path(__file__).with_suffix(".swift"), "-o", target],
                   check=True)


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode()


def event(kind, **fields):
    return (b"event: response." + kind.encode() + b"\ndata: " +
            encode(dict(type="response." + kind, **fields)) + b"\n\n")


def reply(text):
    return dict(status="completed", output=[dict(type="message", role="assistant",
                content=[dict(type="output_text", text=text)])])


def samples():
    text = "本機測試🌊"
    token = "趁天氣好去爬山🌳"
    ids = [f"model-{i:05}" for i in range(16000)]
    models = encode(dict(data=[dict(id=name, metadata="x" * 80) for name in ids]))
    # 合成不需顯示的長欄位，避免把外部模型的內容放進測試。
    large = reply(text)
    large["output"].insert(0, dict(type="reasoning", encrypted_content="a" * (6 << 20)))
    cases = {
        "small": (event("output_text.delta", delta=text) + event("completed", response=reply(text)), text),
        "json": (encode(large), text),
        "sse": (event("completed", response=large), text),
        "comments": (b":" + b"x" * (6 << 20) + b"\n\n" + event("completed", response=reply(text)), text),
        "models": (models, ",".join(ids)),
    }
    for count in (512, 8192):
        answer = token * count
        stream = event("output_text.delta", delta=token) * count + event("completed", response=reply(answer))
        cases[f"deltas-{count}"] = (stream, answer)
    return cases


class Loopback(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        assert self.path == "/v1/models"
        self.reply("models")

    def do_POST(self):
        assert self.path == "/v1/responses"
        request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        assert request["stream"] == (request["model"] != "json")
        self.reply(request["model"])

    def reply(self, name):
        data = self.server.cases[name][0]
        self.send_response(200)
        mime = "application/json" if name in ("json", "models") else "text/event-stream"
        self.send_header("Content-Type", mime)
        if name != "comments":
            self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


def measure(program, endpoint, name, expected):
    run = subprocess.run(["/usr/bin/time", "-l", program, endpoint, name],
                         capture_output=True, text=True, timeout=30, check=True)
    digest, ms = run.stdout.strip().splitlines()[-2:]
    if digest != expected:
        raise ValueError(f"{name} 的輸出有變化，請檢查 {program.name}")
    counters = [int(re.search(r"(\d+)\s+" + key, run.stderr)[1])
                for key in ("peak memory footprint", "instructions retired")]
    return [float(ms), *counters]


def compare(server, versions, output, rounds):
    endpoint = f"http://127.0.0.1:{server.server_port}/v1"
    writer = csv.writer(output)
    writer.writerow(["案例", "本文位元組", "版本", "輪次", "請求耗時毫秒", "程序峰值位元組", "CPU指令數", "結果摘要"])
    for name, (body, expected) in server.cases.items():
        rows = {key: [] for key, _ in versions}
        digest = hashlib.sha256(expected.encode()).hexdigest()
        for i in range(rounds + 1):
            for label, program in (versions if i % 2 == 0 else versions[::-1]):
                values = measure(program, endpoint, name, digest)
                if i:
                    rows[label].append(values)
                    writer.writerow([name, len(body), label, i, *values, digest])
        for label, stats in rows.items():
            ms, peak, cpu = (statistics.median(col) for col in zip(*stats))
            print(f"{name} {label}　{ms:.3f} 毫秒　{peak / 2**20:.3f} MiB　{cpu / 1e6:.2f} 百萬指令", flush=True)
        output.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="新的 CSV 檔案")
    parser.add_argument("--before", type=Path, help="對照版的 apple-app 目錄")
    parser.add_argument("--rounds", type=int, default=25, help="每個版本暖機後的量測次數")
    parser.add_argument("--framework", type=Path, default=APP /
                        ".build/apple-source-packages/artifacts/llama/llama/llama.xcframework/macos-arm64_x86_64",
                        help="內含 llama.framework 的資料夾")
    args = parser.parse_args()
    if args.rounds < 1 or args.output.exists():
        parser.error("量測次數須大於零，輸出路徑不可是既有檔案。")
    with tempfile.TemporaryDirectory() as tmp:
        versions = []
        if args.before:
            versions.append(("原版", Path(tmp, "original")))
            build(args.before, args.framework, versions[-1][1])
        versions.append(("新版", Path(tmp, "updated")))
        build(APP, args.framework, versions[-1][1])
        with ThreadingHTTPServer(("127.0.0.1", 0), Loopback) as server:
            server.cases = samples()
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                with args.output.open("x", encoding="utf-8-sig", newline="") as output:
                    compare(server, versions, output, args.rounds)
            finally:
                server.shutdown()
                thread.join()


if __name__ == "__main__":
    main()
