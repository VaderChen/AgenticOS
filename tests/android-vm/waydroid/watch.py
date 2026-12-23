"""只管理這一輪的 QEMU，逾時或中斷都要釋放資源。"""
import signal
import subprocess
import sys


def interrupted(signum, frame):
    raise SystemExit(128 + signum)


def run(command, timeout=160):
    for sig in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, interrupted)
    proc = subprocess.Popen(command)
    try:
        print(f"QEMU_PID={proc.pid}", flush=True)
        return proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        raise SystemExit("QEMU 逾時")
    finally:
        for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(sig, signal.SIG_IGN)
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        print(f"QEMU_EXIT={proc.returncode}", flush=True)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--timeout"]:
        sys.exit(run(sys.argv[3:], int(sys.argv[2])))
    sys.exit(run(sys.argv[1:]))
