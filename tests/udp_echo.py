#!/usr/bin/env python3
"""Run on Ubuntu after xv6 shell starts udpecho 2000."""
import argparse
import socket

p = argparse.ArgumentParser()
p.add_argument("--port", type=int, default=12000)
p.add_argument("--timeout", type=float, default=3)
a = p.parse_args()
cases = [b"a", b"abcde", b"a\x00b", bytes(range(256)), b"x" * 511, b"y" * 512]
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    s.settimeout(a.timeout)
    for data in cases:
        s.sendto(data, ("127.0.0.1", a.port))
        got, addr = s.recvfrom(2048)
        assert got == data, (len(data), len(got), addr)
        print(f"udp echo length={len(data)} pass")
