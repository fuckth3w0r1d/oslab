#!/usr/bin/env python3
"""在 QEMU 中运行综合实验的自测程序并检查关键输出。

每个用例单独启动一个 QEMU 进程，读到期望的输出行就结束该进程，
因此一个用例里残留的文件、进程和内存不会影响下一个用例。用法：

    python3 tests/run.py              # 全部用例
    python3 tests/run.py pgtbltest    # 只跑指定用例
    CPUS=2 python3 tests/run.py       # 指定 CPU 数
    QEMU_TIMEOUT=300 python3 tests/run.py
"""

import os
import select
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# (用例名, shell 命令, 期望出现的输出行, 超时秒数)
CASES = [
    ("ostest", "ostest all", ["ostest: ALL PASSED"], 90),
    ("pgtbltest", "pgtbltest", [
        "pgaccess_test: OK",
        "ugetpid_test: OK",
        "ksuper_test: OK",
        "superpg_fork: OK",
        "superpg_free: OK",
        "pgtbltest: all tests succeeded",
    ], 120),
    ("kalloctest", "kalloctest", ["test1 OK", "test2 OK", "test3 OK"], 300),
    ("sysinfotest", "sysinfotest", ["sysinfotest: OK"], 60),
    ("bttest", "bttest", ["bttest: OK"], 60),
    ("alarmtest", "alarmtest", ["test0 passed", "test1 passed", "test2 passed",
                                "test3 passed"], 90),
    ("cowtest", "cowtest", ["ALL COW TESTS PASSED"], 120),
    ("mmaptest", "mmaptest", ["mmaptest: all tests succeeded"], 180),
    ("mmapextra", "mmapextra", ["mmapextra: all tests succeeded"], 180),
    ("rwlktest", "rwlktest", ["4/4 CPUs succeeded"], 90),
    ("schedtest-preempt", "schedtest preempt", ["schedtest preempt: OK"], 90),
    ("schedtest-feedback", "schedtest feedback", ["schedtest feedback: OK"], 90),
    ("schedtest-aging", "schedtest aging", ["schedtest aging: OK"], 120),
    # bigfile 要写满 65803 个数据块，在较慢的机器上需要数分钟。
    ("bigfile", "bigfile", ["bigfile done; ok"], 900),
    ("symlinktest", "symlinktest", ["test concurrent symlinks: ok"], 120),
    # usertests 会写满 MAXFILE 个块，需要数分钟。
    ("usertests", "usertests -q", ["ALL TESTS PASSED"], 1500),
    ("trace", "trace 65536 echo hi", ["syscall write"], 60),
    ("sandbox", "sandbox 32768 - cat README", ["cat: cannot open README"], 60),
    ("sbtest-escape", "sandbox 32768 - sbtest escape", ["sbtest: escape confined"], 60),
    ("sbtest-forkpath", "sandbox 32768 README sbtest forkpath", [
        "sbtest: forkpath child README ok",
        "sbtest: forkpath child exec.sh denied",
    ], 60),
    ("primes", "primes", ["prime 37"], 60),
    ("pipe-stats", "echo hi | cat; stats", ["tot="], 60),
]


def run_case(cmd, expect, cpus, timeout):
    """启动 QEMU 执行一条命令，收集输出直到所有期望行出现或超时。"""
    args = [
        "qemu-system-riscv64",
        "-machine", "virt", "-bios", "none",
        "-kernel", os.path.join(ROOT, "kernel/kernel"),
        "-m", "256M", "-smp", str(cpus), "-nographic",
        "-snapshot",
        "-global", "virtio-mmio.force-legacy=false",
        "-drive", "file=fs.img,if=none,format=raw,id=x0",
        "-device", "virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0",
    ]
    proc = subprocess.Popen(args, cwd=ROOT, stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    fd = proc.stdout.fileno()
    buf = b""

    def pump(deadline):
        nonlocal buf
        while time.time() < deadline:
            r, _, _ = select.select([fd], [], [], 0.3)
            if not r:
                if proc.poll() is not None:
                    return True
                continue
            chunk = os.read(fd, 65536)
            if not chunk:
                return True
            buf += chunk
        return False

    # 内核启动后 shell 才可交互，先等提示符出现再下发命令。
    start = time.time()
    while time.time() - start < 90:
        if buf.rstrip().endswith(b"$"):
            break
        if pump(time.time() + 0.3):
            break

    try:
        proc.stdin.write((cmd + "\n").encode())
        proc.stdin.flush()
    except (BrokenPipeError, ValueError, OSError):
        pass

    deadline = time.time() + timeout
    ok = False
    while time.time() < deadline:
        pump(time.time() + 0.5)
        text = buf.decode(errors="replace")
        if all(e in text for e in expect):
            ok = True
            break
        if proc.poll() is not None:
            break
    lines = buf.decode(errors="replace").replace("\r", "").splitlines()

    proc.kill()
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        pass
    try:
        proc.stdin.close()
    except OSError:
        pass
    return ok, lines


def main():
    cpus = int(os.environ.get("CPUS", "4"))
    budget = int(os.environ.get("QEMU_TIMEOUT", "0"))
    wanted = sys.argv[1:]
    if wanted:
        known = {c[0] for c in CASES}
        unknown = [w for w in wanted if w not in known]
        if unknown:
            print(f"error: unknown test case(s): {', '.join(unknown)}", file=sys.stderr)
            return 1
    cases = [c for c in CASES if not wanted or c[0] in wanted]
    if not cases:
        print("error: no test cases selected", file=sys.stderr)
        return 1

    failures = []
    for name, cmd, expect, timeout in cases:
        if budget:
            timeout = budget
        ok, lines = run_case(cmd, expect, cpus, timeout)
        if ok:
            print(f"[ OK ] {name}", flush=True)
        else:
            failures.append(name)
            print(f"[FAIL] {name}: 缺少 {expect}", flush=True)
            for line in [l for l in lines if l.strip()][-10:]:
                print(f"       | {line}", flush=True)

    print(f"\n{len(cases) - len(failures)}/{len(cases)} passed", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
