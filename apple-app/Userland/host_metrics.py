"""用 Darwin 公開的 Mach 計數器提供客體可讀的 CPU 與記憶體資料。"""
import ctypes as c
import os
from contextlib import contextmanager

lib = c.CDLL(None)
word = c.c_uint32


class VMStatistics(c.Structure):
    # Mach HOST_VM_INFO64 的前綴含實體頁面、交換及壓縮資料。
    _fields_ = [("free", word), ("active", word), ("inactive", word), ("wired", word),
                ("counters", c.c_uint64 * 9), ("purgeable", word), ("speculative", word),
                ("decompressions", c.c_uint64), ("compressions", c.c_uint64),
                ("swapins", c.c_uint64), ("swapouts", c.c_uint64),
                ("compressor", word), ("throttled", word), ("file_backed", word), ("anonymous", word)]


class SwapUsage(c.Structure):
    _fields_ = [("total", c.c_uint64), ("available", c.c_uint64), ("used", c.c_uint64),
                ("page_size", word), ("encrypted", word)]


def sysctl(name, result):
    size = c.c_size_t(c.sizeof(result))
    return lib.sysctlbyname(name, c.byref(result), c.byref(size), None, 0) == 0


@contextmanager
def host_port():
    task = word.in_dll(lib, "mach_task_self_").value
    host = lib.mach_host_self()
    try:
        yield host, task
    finally:
        lib.mach_port_deallocate(task, host)


def cpu_stat():
    processors, count = word(), word()
    data = c.POINTER(word)()
    with host_port() as (host, task):
        if lib.host_processor_info(host, 2, c.byref(processors), c.byref(data), c.byref(count)):
            return None
        try:
            if not processors.value or count.value != processors.value * 4:
                return None
            cores = []
            for i in range(0, count.value, 4):
                user, system, idle, nice = data[i:i + 4]
                cores.append((user, nice, system, idle))
            rows = [("cpu", map(sum, zip(*cores)))]
            rows.extend((f"cpu{i}", ticks) for i, ticks in enumerate(cores))
            return "".join(f"{name} {' '.join(map(str, ticks))}\n" for name, ticks in rows).encode()
        finally:
            lib.mach_vm_deallocate(task, c.cast(data, c.c_void_p), c.c_uint64(count.value * c.sizeof(word)))



def memory_info():
    total = c.c_uint64()
    if not sysctl(b"hw.memsize", total):
        return None
    values = (word * 128)()
    count = word(len(values))
    with host_port() as (host, _):
        complete = (not lib.host_statistics64(host, 4, values, c.byref(count))
                    and count.value * c.sizeof(word) >= c.sizeof(VMStatistics))
        if not complete:
            count = word(len(values))
            if lib.host_statistics(host, 2, values, c.byref(count)) or count.value < 4:
                return None
    kib = os.sysconf("SC_PAGE_SIZE") // 1024
    available = min(total.value // 1024, (values[0] + values[2]) * kib)
    result = {"MemTotal": total.value // 1024, "MemFree": values[0] * kib,
              "MemAvailable": available, "Active": values[1] * kib,
              "Inactive": values[2] * kib, "Unevictable": values[3] * kib,
              "AgenticOSEstimated": 1}
    if complete:
        vm = VMStatistics.from_buffer(values)
        result.update({"AnonPages": vm.anonymous * kib, "AgenticOSFileBacked": vm.file_backed * kib,
                       "AgenticOSWired": vm.wired * kib, "AgenticOSPurgeable": vm.purgeable * kib,
                       "AgenticOSCompressed": vm.compressor * kib,
                       "AgenticOSSwapIn": vm.swapins * kib, "AgenticOSSwapOut": vm.swapouts * kib})
    swap = SwapUsage()
    if sysctl(b"vm.swapusage", swap) and swap.used <= swap.total:
        result.update({"SwapTotal": swap.total // 1024, "SwapFree": (swap.total - swap.used) // 1024})
    return "".join(f"{name}: {size} kB\n" for name, size in result.items()).encode()
