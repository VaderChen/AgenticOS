"""取樣本輪的 RSS 與 CPU 時間。另列 QEMU 及整組執行程序的 macOS 實體記憶體記帳。"""
import ctypes
import json
from pathlib import Path
from statistics import median
import subprocess
import sys
import time


class Usage(ctypes.Structure):
    # Darwin sys/resource.h 的 rusage_info_v2，從 ri_uuid 到 ri_diskio_byteswritten。
    _fields_ = [('uuid', ctypes.c_uint8 * 16), ('before_rss', ctypes.c_uint64 * 6),
                ('rss', ctypes.c_uint64), ('footprint', ctypes.c_uint64),
                ('rest', ctypes.c_uint64 * 10)]


usage = getattr(ctypes.CDLL(None), 'proc_pid_rusage', None) if sys.platform == 'darwin' else None
if usage:
    usage.argtypes = (ctypes.c_int, ctypes.c_int, ctypes.POINTER(Usage))
    usage.restype = ctypes.c_int


def sample(root, footprint=None, group_footprint=None):
    rows = {}
    for line in subprocess.check_output(
            ["/bin/ps", "-axo", "pid=,ppid=,rss=,time=,comm="], text=True).splitlines():
        fields = line.split(None, 4)
        if len(fields) == 5:
            pid, parent, rss, cpu, name = fields
            rows[int(pid)] = int(parent), int(rss), cpu, Path(name).name
    ids = {root}
    while True:
        children = {pid for pid, (parent, *_) in rows.items() if parent in ids} - ids
        if not children:
            break
        ids.update(children)
    answer = {}
    charges = []
    complete = True
    for pid in ids & rows.keys():
        parent, rss, cpu, name = rows[pid]
        qemu_child = parent in rows and (rows[parent][3].startswith("qemu-system-") or rows[parent][3] == "qemu")
        group = ("qemu" if name.startswith("qemu-system-") or name == "qemu" else
                 "aos-memory" if qemu_child and name.lower().startswith("python") else
                 name if name in ("aos-gles", "aos-video", "aos-audio") else
                 "mac" if name == "AgenticOS" else "worker" if name == "agenticos" else None)
        if group is not None:
            seconds = 0
            for part in cpu.split(":"):
                seconds = seconds * 60 + float(part)
            old_rss, old_seconds = answer.get(group,(0,0))
            answer[group] = [old_rss+rss, old_seconds+seconds]
            if usage and (group_footprint is not None or (group == 'qemu' and footprint is not None)):
                info = Usage()
                if usage(pid, 2, ctypes.byref(info)) == 0:
                    charges.append(info.footprint)
                    if group == 'qemu' and footprint is not None:
                        footprint.append(info.footprint // 1024)
                else:
                    complete = False
    # 不把未讀到的程序視為零，也不把不同時間點的峰值相加。
    if group_footprint is not None and 'qemu' in answer and charges and complete:
        group_footprint.append(sum(charges) // 1024)
    return answer


def running_window(trace, group_charges):
    """限定在虛擬機存活期間，避免首次解壓安裝檔的時間稀釋 CPU 數據。"""
    rows = [(t, procs) for t, procs in trace if 'qemu' in procs]
    if len(rows) < 2:
        return None
    start, initial = rows[0]
    duration = rows[-1][0] - start
    if duration <= 0:
        return None
    # 結束時部分輔助程序會先離開，採每一組最後可觀測到的累計時間。
    latest = {}
    rss = []
    for _, procs in rows:
        rss.append(sum(v[0] for v in procs.values()))
        for key, (_, seconds) in procs.items():
            latest[key] = max(latest.get(key, 0), seconds)
    used = sum(latest.values()) - sum(v[1] for v in initial.values())
    result = dict(seconds=round(duration, 2), samples=len(rows), cpu_seconds=round(used, 2),
                  cpu_percent=round(100*used/duration, 2), median_rss_KiB=median(rss))
    charges = dict(group_charges)
    complete = [charges[t] for t, _ in rows if t in charges]
    result['footprint_samples'] = len(complete)
    if complete:
        result['median_footprint_KiB'] = median(complete)
    return result


def main(path, command):
    start = time.monotonic()
    trace = []
    charges = []
    group_charges = []
    proc = subprocess.Popen(command)
    try:
        while proc.poll() is None:
            stamp = round(time.monotonic()-start, 2)
            footprint = []
            group = []
            trace.append([stamp, sample(proc.pid, footprint, group)])
            if group:
                group_charges.append([stamp, group[0]])
            if footprint:
                charges.append([stamp, sum(footprint)])
            time.sleep(.5)
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait()
    result = {"exit": proc.returncode, "elapsed": round(time.monotonic()-start, 2)}
    result["peak_total_rss_KiB"] = max((sum(v[0] for v in data.values()) for _, data in trace), default=0)
    for key in ("qemu", "mac", "worker", "aos-gles", "aos-video", "aos-audio", "aos-memory"):
        series = [data[key] for _, data in trace if key in data]
        if series:
            result[key] = dict(peak_rss_KiB=max(x for x, _ in series),
                               cpu_seconds=max(y for _, y in series), samples=len(series))
    if charges:
        result["peak_qemu_footprint_KiB"] = max(x for _, x in charges)
    if group_charges:
        result["peak_group_footprint_KiB"] = max(x for _, x in group_charges)
    if proc.returncode == 0:
        window = running_window(trace, group_charges)
        if window:
            result['running'] = window
    print(result, flush=True)
    path.write_text(json.dumps(dict(result, start_monotonic=start, trace=trace,
                                    qemu_footprint_KiB=charges, group_footprint_KiB=group_charges))+"\n")
    return proc.returncode


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]), sys.argv[2:]))
