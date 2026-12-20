"""用逐日推算及模擬任務延誤，驗證亂序任務的起訖日與總浮時。"""
import datetime
import json
import random
import subprocess
import sys


def advance(day, count, weekdays):
    while count or (weekdays and day.weekday() >= 5):
        if not weekdays or day.weekday() < 5:
            count -= 1
        day += datetime.timedelta(days=1)
    return str(day)


def check(cli, rng, weekdays):
    start = datetime.date(2020, 1, 1) + datetime.timedelta(days=rng.randrange(3650))
    rows, first, ends, predecessors = [], [], [], []
    for i in range(rng.randint(1, 16)):
        deps = rng.sample(range(i), rng.randint(0, min(i, 4)))
        predecessors.append(deps)
        first.append(max((ends[j] for j in deps), default=0))
        length = rng.randint(1, 24)
        ends.append(first[i] + length)
        rows.append(f'{i}\t第{i}項\t{length}\t' + ','.join(map(str, deps)))
    rng.shuffle(rows)
    req = dict(start=str(start), rows='\n'.join(rows), weekdays=weekdays)
    result = json.loads(subprocess.check_output(
        [cli, '--project-schedule', '-'], input=json.dumps(req).encode()))
    assert result['finish'] == advance(start, max(ends) - 1, weekdays)
    assert [t['id'] for t in result['tasks']] == [r.split('\t')[0] for r in rows]
    for task in result['tasks']:
        i = int(task['id'])
        assert task['start'] == advance(start, first[i], weekdays)
        assert task['finish'] == advance(start, ends[i] - 1, weekdays)
        assert task['critical'] == (task['slack'] == 0)
        # 每次只延後一項。正好用完浮時應能準時完工，再延一天則必須逾期。
        for delay in [task['slack'], task['slack'] + 1]:
            times = []
            for k, deps in enumerate(predecessors):
                ready = max((times[j] for j in deps), default=0)
                times.append(ready + ends[k] - first[k] + (delay if k == i else 0))
            assert (max(times) > max(ends)) == (delay > task['slack'])


if __name__ == '__main__':
    random_source = random.Random(413)
    for sample in range(100):
        check(sys.argv[1] if len(sys.argv) > 1 else 'target/debug/agenticos',
              random_source, bool(sample % 2))
    print('100 組亂序相依圖，日期逐日推算與延後邊界核對通過。')
