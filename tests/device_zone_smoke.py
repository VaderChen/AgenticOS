"""離線檢查桌面啟動的終端機、暫時指定城市及同一時差的不同來源。"""
from datetime import datetime
import json
import os
import subprocess
import sys


def check(executable, tz, desktop, source, expected, origin, seconds):
    env = os.environ.copy()
    env.pop("AGENTICOS_DEVICE_ZONE", None)
    env.update(TZ=tz, AGENTICOS_CLOCK_ZONE=desktop, AGENTICOS_CLOCK_SOURCE=source)
    raw = subprocess.check_output(
        [executable, "--time-zone", "--json"], env=env, text=True, timeout=15
    )
    result = json.loads(raw)
    assert (result["zone"], result["source"], result["offset_seconds"]) == (
        expected, origin, seconds
    ), (tz, result)
    assert datetime.fromisoformat(result["local_time"]).utcoffset().total_seconds() == seconds
    assert "network" not in result and "comparison" not in result


for binary in sys.argv[1:] or ["target/debug/agenticos"]:
    tw, cn = "Asia/Taipei", "Asia/Shanghai"
    for source in ("default", "network", "device"):
        check(binary, "CST-8", tw, source, tw, source, 28800)
        check(binary, cn, tw, source, cn, "TZ", 28800)
        check(binary, tw, cn, source, tw, "TZ", 28800)
    for alias in ("ROC", ":Asia/Taipei", ":/usr/share/zoneinfo/Asia/Taipei"):
        check(binary, alias, cn, "network", tw, "TZ", 28800)
    check(binary, "Asia/Tokyo", tw, "network", "Asia/Tokyo", "TZ", 32400)
    check(binary, "UTC-8", tw, "network", None, "TZ", 28800)
    print(os.path.basename(binary), "時區來源、同時差切換城市、別名、無城市偏移等 14 項離線驗證通過")
