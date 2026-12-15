"""用獨立的付款配對搜尋驗證最少筆數，並檢查所有付款後餘額歸零。"""
from decimal import Decimal
from functools import lru_cache
import json
from random import Random
import subprocess
import sys


@lru_cache(None)
def minimum(net):
    if not net:
        return 0
    first, *others = net
    choices = []
    for i, balance in enumerate(others):
        if first * balance < 0:
            rest = others.copy()
            rest[i] += first
            choices.append(1 + minimum(tuple(sorted(n for n in rest if n))))
    return min(choices)


def check(paid, decimals):
    people = [dict(name=str(i), paid=str(amount)) for i, amount in enumerate(paid)]
    data = dict(decimals=decimals, people=people, reduce_transfers=True)
    result = json.loads(subprocess.check_output(
        [sys.argv[1], "--split-bill"], input=json.dumps(data).encode(), timeout=5))
    info = result["settlement"]
    net = {p["name"]: Decimal(p["balance"]) for p in result["people"]}
    amounts = tuple(sorted(n for n in net.values() if n))
    transfers = result["transfers"]
    assert len(transfers) == info["count"] <= info["original"]
    if len(amounts) <= 9:
        assert info["optimal"] and len(transfers) == minimum(amounts), result
    for t in transfers:
        value = Decimal(t["amount"])
        payer, recipient = t["from"], t["to"]
        assert 0 < value <= min(-net[payer],net[recipient])
        net[payer] += value
        net[recipient] -= value
    assert not any(net.values())
    return info


rng = Random(20261215)
for n in range(2,10):
    for precision in (0,2):
        for _ in range(4):
            check([rng.randrange(21) for _ in range(n)], precision)
for n in (16, 32):
    # 應攤 100，第一個收款人只收 1，最後一個才收 1 的付款人打亂原始配對。
    half = n // 2
    plan = check([100+i for i in range(1,half+1)]+[100-i for i in range(half,0,-1)],0)
    assert plan["optimal"] and plan["count"]==half and plan["original"]>half
check(["999999999.99"]*7+["0.01"]*25,2)
print("64 組獨立最少筆數比對、16 人精確解、32 人大額與結清驗證通過")
