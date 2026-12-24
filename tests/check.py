"""From the repo root: python3 tests/check.py [1|3]. Needs pexpect."""
import os, subprocess, sys, time, socket, pexpect, re
from pathlib import Path

cpus = int(sys.argv[1]) if len(sys.argv) > 1 else 3
assert cpus in (1, 3)
subprocess.run(["make", "-s", "kernel/kernel", "fs.img"], check=True)
q = pexpect.spawn("make", ["-s", "qemu", f"CPUS={cpus}"], encoding="utf-8", timeout=10)
q.logfile_read = sys.stdout

def command(cmd, want):
    q.sendline(cmd)
    q.expect_exact(want)
    q.expect_exact("$ ")

def host(case):
    return subprocess.check_output(["python3", "nettest.py", case], timeout=12, text=True)

try:
    print("QEMU CPUS =", cpus)
    q.expect_exact("rustnet c callback: 42")
    q.expect_exact("rustnet probe: 42")
    q.expect_exact("$ ")
    command("ls", "nettest")
    command("echo hello", "hello\r\nhello")
    command("ifconfig", "10.0.2.15")
    print(host("rxone"))
    q.expect_exact("ip_rx: received an IP packet")
    command("netstat", "udp queued=0")
    for case in ["txone", "tx32"]:
        with subprocess.Popen(["python3", "-u", "nettest.py", case],
                              stdout=subprocess.PIPE, text=True) as p:
            try:
                print(p.stdout.readline().strip())
                q.sendline("nettest " + case)
                result = p.communicate(timeout=10)[0]
                print(result.strip())
                assert "OK" in result and "unexpected" not in result
                q.expect_exact("$ ")
            finally:
                if p.poll() is None:
                    p.terminate()
    for i in range(2):
        print(host("rx32"))
        command("netstat", "unbound=" + str(1 + 32 * (i + 1)))
    command("ping 10.0.2.2", "4 attempts, 4 received")
    command("arp", "10.0.2.2")
    q.sendline("udpecho 2000")
    q.expect_exact("ready on 2000")
    print()
    subprocess.run(["python3", "tests/udp_echo.py"], check=True)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(3)
        for i in range(1000):
            data = i.to_bytes(4, "big") + b"\x00ring"
            s.sendto(data, ("127.0.0.1", 12000))
            assert s.recv(256) == data
    print("\n1000/1000 sequential binary UDP echoes OK")
    print("PASS CPUS =", cpus)
finally:
    if q.isalive():
        q.send("\x01x")
        q.expect(pexpect.EOF, timeout=4)
    q.close()
