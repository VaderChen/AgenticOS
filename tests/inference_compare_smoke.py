"""在隔離家目錄核對推論報表的 CLI、直接工具與按需 MCP。"""
import json
import subprocess
import sys
import tempfile


def sample(backend, first, total, tokens, duration):
    return dict(model="demo-7b", backend=backend, first_text_ms=first, elapsed_ms=total,
                generated_tokens=tokens, generation_ms=duration, prompt="private")


base = dict(workload="demo-v1", max_output_tokens=64,
            samples=[sample("cpu", 200, 1000, 20, 800)], pid=736)
current = dict(workload="demo-v1", max_output_tokens=64, baseline=base,
               samples=[sample("vulkan", 100, 800, 20, 600),
                        sample("vulkan", 150, 900, 30, 800)])
current["limits"] = dict(max_first_text_p95_ms=150, max_elapsed_p95_ms=900,
                         min_generation_tps=35.71, min_end_to_end_tps=29.41, min_runs=2,
                         max_first_text_p95_rise_pct=0, max_elapsed_p95_rise_pct=0,
                         max_generation_drop_pct=0, max_end_to_end_drop_pct=0)
text = json.dumps(current)
tool = "inference_report"
with tempfile.TemporaryDirectory() as home:
    def call(args, body):
        return subprocess.check_output([sys.argv[1], *args], input=body.encode(),
                                       env={"HOME": home, "PATH": "/usr/bin:/bin"}, timeout=12).decode()

    raw = call(["--inference-report", "-"], text)
    assert "private" not in raw and "pid" not in raw
    report = json.loads(raw)
    assert report["checks"]["passed"] and len(report["checks"]["metrics"]) == 9
    assert json.loads(call(["--inference-report", "-", "--fail-on-limit"], text)) == report
    def strict(data):
        return subprocess.run([sys.argv[1], "--inference-report", "--fail-on-limit", "-"],
                              input=json.dumps(data), text=True, capture_output=True,
                              env={"HOME": home, "PATH": "/usr/bin:/bin"}, timeout=12)
    assert strict(base).returncode
    slower = dict(base, baseline={k:v for k,v in current.items() if k not in ("limits","baseline")},
                  limits=dict(max_elapsed_p95_rise_pct=11.11))
    missed = strict(slower)
    assert missed.returncode and not json.loads(missed.stdout)["checks"]["passed"]
    slower["limits"]["max_elapsed_p95_rise_pct"] = 11.12
    assert strict(slower).returncode == 0
    del slower["baseline"]
    missing = strict(slower)
    assert missing.returncode and json.loads(missing.stdout)["checks"]["metrics"]["max_elapsed_p95_rise_pct"]["actual"] is None
    for invalid in (None, {}, [], {"typo": 1}, {"min_runs": True}, {"min_runs": 129},
                    {"min_runs": 1.5}, {"min_generation_tps": -1}, {"max_elapsed_p95_ms": "1"}):
        bad = strict(dict(current, limits=invalid))
        assert bad.returncode and not bad.stdout
    missed = strict(dict(current, limits=dict(min_generation_tps=35.715)))
    assert missed.returncode and not json.loads(missed.stdout)["checks"]["passed"]
    unavailable = strict(dict(samples=[sample("cpu", 0, 0, 1, 1)], limits=dict(min_end_to_end_tps=0)))
    assert unavailable.returncode and json.loads(unavailable.stdout)["checks"]["metrics"]["min_end_to_end_tps"]["actual"] is None
    change = report["comparison"]
    assert change["workload_verified"] and change["baseline"]["backend"] == "cpu"
    assert change["first_text_ms"]["p50"] == dict(delta=-100, change_pct=-50)
    assert change["elapsed_ms"]["p95"] == dict(delta=-100, change_pct=-10)
    assert abs(report["end_to_end_tokens_per_second"] - 50000 / 1700) < 1e-9
    assert abs(report["generation_tokens_per_second"] - 50000 / 1400) < 1e-9
    assert json.loads(call(["--local-tool", tool], json.dumps(dict(request=text)))) == report
    for deferred in (False, True):
        params = dict(name=tool, arguments=dict(request=text))
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                    dict(method="notifications/initialized"),
                    dict(id=2, method="tools/call", params=params)]
        body = "".join(json.dumps(dict(jsonrpc="2.0", **r)) + "\n" for r in requests)
        args = ["--mcp", "--allow", tool] + (["--defer-tools"] if deferred else [])
        result = json.loads(call(args, body).splitlines()[-1])["result"]
        assert result["structuredContent"] == report
print("推論基準比較的 CLI、本機工具、直接與按需 MCP 均通過")
