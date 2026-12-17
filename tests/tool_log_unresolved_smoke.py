"""以隔離的工具紀錄核對重試後仍需處理的項目。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def record(call, target, result, run="first", thread="local", **extra):
    return dict(Thread=thread, Run=run, Call=call, Name="probe",
                Arguments="cli " + json.dumps({"target": target}), Result=json.dumps(result), **extra)


with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "desktop.json"
    attempts = ["first", "second"]
    failed = {"error": "missing"}
    unknown = {"execution_state": "outcome_unknown"}
    data = dict(Current="local", Threads=[
        dict(ID="local", QuestionAttempts=attempts, LastSavedRun="second",
             Messages=[dict(role="user")], QuestionTraces=[dict(first=1, last=1, runs=attempts)]),
        dict(ID="other")], Observations=[
            record("old", "previous", failed, run="older"),
            record("a", "A", failed), record("b", "B", failed),
            record("c", "C", unknown), record("d", "D", unknown),
            record("e", "E", {"error": "batch_interrupted"}, NotDispatched=True),
            record("a2", "A", {"receipt": "fixed"}, run="second"),
            record("a3", "A", {"receipt": "later"}, run="second"),
            record("fresh", "F", {}, run="second"),
            record("b2", "B", {}, run="second", thread="other"),
            record("c2", "C", {}, run="second"),
            record("d2", "D", {"execution_state": "state_verified"}, run="second"),
        ])
    path.write_text(json.dumps(data))
    before = path.read_bytes()

    def query(*args):
        return json.loads(subprocess.check_output(
            [sys.argv[1], "--tool-log", "--data-dir", directory, *args], timeout=10))

    latest = query("--latest-question", "--unresolved", "--summary-json")
    assert latest["total"] == 3, latest
    assert all(latest["status_counts"][s] == 1 for s in ("failed", "not_dispatched", "outcome_unknown"))
    assert query("--question", "1", "--unresolved", "--summary-json") == latest
    assert query("--latest-question", "--unresolved", "--contains", "missing", "--json")["total"] == 1
    assert query("--latest-question", "--state", "failed", "--json")["total"] == 2
    recovered = query("--latest-question", "--recovered", "--summary-json")
    assert recovered["total"] == 2, recovered
    assert all(recovered["status_counts"][s] == 1 for s in ("returned", "state_verified"))
    assert query("--question", "1", "--recovered", "--summary-json") == recovered
    def matches(word):
        return query("--latest-question", "--recovered", "--contains", word, "--json")["total"]
    assert matches("fixed") == 1 and matches("later") == 0
    assert matches("missing") == 0
    assert query("--latest-question", "--recovered", "--pointer", "/receipt",
                 "--equals", '"fixed"', "--json")["total"] == 1
    assert query("--latest-question", "--recovered", "--pointer", "/receipt",
                 "--equals", '"later"', "--json")["total"] == 0
    assert before == path.read_bytes()
    # 同一操作再次失敗時，舊的成功證據不再列入，直到下一筆恢復回覆。
    data["Observations"].append(record("a4", "A", failed, run="second"))
    path.write_text(json.dumps(data))
    assert matches("fixed") == 0
    assert query("--latest-question", "--unresolved", "--json")["total"] == 4
    data["Observations"].append(record("a5", "A", {"receipt":"restored"}, run="second"))
    path.write_text(json.dumps(data))
    assert matches("restored") == 1 and matches("fixed") == 0
    print("跨回合重試、隔離對話、未確認結果、未派送與原始紀錄保留通過")
