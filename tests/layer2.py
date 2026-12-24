"""Use an inherited socketpair as the entire Ethernet segment. No TAP or root."""
import socket, struct, subprocess, sys, time, pexpect, os
from pathlib import Path

cpus = int(sys.argv[1]) if len(sys.argv) > 1 else 3
assert cpus in (1, 3)
subprocess.run(["make", "-s", "kernel/kernel", "fs.img"], check=True)
host, nic = socket.socketpair()
host.settimeout(3)
guest = bytes.fromhex("525400123456")
mac = bytes.fromhex("52550a000202")
src = socket.inet_aton("10.0.2.2")
dst = socket.inet_aton("10.0.2.15")
pack = struct.pack

def checksum(b):
    b += b"\0" * (len(b) % 2)
    s = sum(t[0] for t in struct.iter_unpack("!H", b))
    while s > 65535:
        s = (s >> 16) + (s & 65535)
    return s ^ 65535

def send(frame):
    host.sendall(pack("!I", len(frame)) + frame)

def take(n):
    result = host.recv(n, socket.MSG_WAITALL)
    assert len(result) == n
    return result

def read():
    n, = struct.unpack("!I", take(4))
    assert 14 <= n <= 1514
    return take(n)

def arp(ip=src, op=1):
    send(guest + mac + pack("!HHHBBH", 2054,1,2048,6,4,op) + mac + ip + guest + dst)
    if op == 1:
        f = read()
        assert f[:12] == mac + guest and f[20:22] == b"\0\2" and f[28:42] == dst + mac + ip

def ip(payload, proto=17, flags=0, ver=0x45):
    h = pack("!BBHHHBBH", ver,0,len(payload)+20,0,flags,64,proto,0) + src + dst
    return guest + mac + b"\x08\x00" + h[:10] + pack("!H", checksum(h)) + h[12:] + payload

def udp(data, port=2000, delta=0, zero=False):
    n = len(data) + 8
    h = pack("!HHHH",12345,port,n+delta,0)
    c = checksum(src+dst+pack("!HH",17,n)+h+data) or 65535
    return h[:6]+pack("!H",0 if zero else c)+data

def packet(data, port=2000):
    send(ip(udp(data,port)))

def receive(port=2000):
    f = read()
    assert f[:12] == mac+guest and f[26:34] == dst+src
    assert checksum(f[14:34]) == 0 and f[23] == 17
    assert f[34:38] == pack("!HH",port,12345) and f[40:42] != bytes(2)
    assert checksum(dst+src+pack("!HH",17,len(f)-34)+f[34:]) == 0
    return f[42:]

def seq(n, start=0):
    return bytes((start+j) % 256 for j in range(n))

def icmp(kind, ident, number):
    p = pack("!BBHHH",kind,0,0,ident,number)+b"abc"
    return ip(p[:2]+pack("!H",checksum(p))+p[4:],1)

def expect(s, timeout=6):
    result = q.expect_exact([s,"panic:","netverify failed"],timeout=timeout)
    assert result == 0, s

# Reuse xv6 QEMU machine options but replace user networking with the socketpair.
args = subprocess.check_output(["make","-sn","qemu",f"CPUS={cpus}"],text=True).splitlines()[-1].split()
args[args.index("-netdev")+1] = f"socket,id=net0,fd={nic.fileno()}"
args[args.index("-object")+1] = f"filter-dump,id=capture,netdev=net0,file=l2-{cpus}.pcap"
from pexpect.fdpexpect import fdspawn
import pty
master, slave = pty.openpty()
proc = subprocess.Popen(args, stdin=slave, stdout=slave, stderr=slave, pass_fds=(nic.fileno(),))
os.close(slave)
nic.close()
q = fdspawn(master,encoding="utf8",timeout=10)
q.logfile_read = sys.stdout
try:
    print("isolated Ethernet CPUS =",cpus)
    expect("$ ")
    arp()
    arp()
    send(icmp(8,0x1234,7))
    f = read()
    assert f[26:34] == dst+src and f[34:] == icmp(0,0x1234,7)[34:]
    assert checksum(f[14:34]) == 0
    print("ARP x2 and ICMP echo id=0x1234 seq=7 abc OK")
    bad = icmp(8,0x1234,7)
    send(bad[:-1])
    send(bad[:-1]+b"!")
    arp()
    q.sendline("netverify")
    expect("bounds ready")
    packet(b"abc")
    for n in [0,1,5,511,11]:
        packet(seq(n))
        time.sleep(.02)
    for b in [b"c",b"x",b"y"]:
        packet(b)
    expect("fifo ready")
    packet(b"x",2002)
    for i in range(1,18):
        packet(bytes([i]))
        time.sleep(.02)
    packet(bytes([200]),2001)
    expect("fifo drained")
    packet(bytes([18]))
    expect("rebind ready")
    packet(b"x",2002)
    packet(bytes([201]),2001)
    expect("new generation")
    packet(b"*",2002)
    expect("readers ready")
    for i in range(100):
        for port in [2000,2001]:
            packet(seq(2,port+i),port)
        replies = {seq(2,port+i) for port in [2000,2001]}
        for _ in range(2):
            f = read()
            port, = struct.unpack("!H", f[34:36])
            assert f[42:] == seq(2,port+i)
            replies.remove(f[42:])
    expect("2 readers x 100 OK")
    for i in range(1000):
        assert receive() == pack("<I",i)
        packet(seq(1,i))
    expect("udp queued=0 full=1 unbound=1 invalid=0")
    expect("1000 bind/send/recv/unbind OK")
    expect("$ ")
    q.sendline("ping 10.0.2.2")
    for i in range(1,5):
        f = read()
        ident, number = struct.unpack("!HH", f[38:42])
        assert number == i
        send(icmp(0,ident ^ 1,i))
        send(icmp(0,ident,i+1))
        send(icmp(0,ident,i)[:-1]+b"!")
    expect("4 attempts, 0 received",8)
    expect("$ ")
    for i in range(3,13):
        arp(src[:3]+bytes([i]))
    q.sendline("arp")
    expect("evictions=3 ")
    expect("$ ")
    arp()
    if cpus == 3:
        print("Waiting 33 s for the 300-tick ARP expiry")
        time.sleep(33)
        q.sendline("ping 10.0.2.2")
        for i in range(1,5):
            frame = read()
            if i == 1:
                assert frame[20:22] == b"\0\1" and frame[38:42] == src
                arp(op=2)
                frame = read()
            assert frame[23] == 1 and frame[34] == 8
            ident, = struct.unpack("!H",frame[38:40])
            send(icmp(0,ident,i))
        expect("4 attempts, 4 received")
        expect("$ ")
        q.sendline("ping 10.0.2.99")
        for _ in range(12):
            frame = read()
            assert frame[20:22] == b"\0\1" and frame[38:42] == src[:3]+b"c"
        expect("4 attempts, 0 received")
        expect("$ ")
        print("ARP expired, resolved once, reused 3 times, unknown peer bounded retries OK")
        arp()
    q.sendline("udpecho 2000")
    expect("ready on 2000")
    p = udp(b"fail")
    tests = [ip(p,ver=0x44),ip(p,flags=8192),ip(p)[:-1],ip(udp(b"",delta=-1)),
             ip(udp(b"X",delta=2)),ip(p[:-1]+b"!"),ip(p)[:24]+b"\0\0"+ip(p)[26:]]
    for i, bad in enumerate(tests):
        send(bad)
        time.sleep(.02)
        data = b"ok\x00" + seq(2,i)
        send(ip(udp(data,zero=(i%2 == 0))))
        assert receive() == data
    print("\n7 invalid IPv4/UDP cases + valid echoes, outgoing checksums OK")
    print("PASS isolated CPUS =", cpus)
finally:
    if proc.poll() is None:
        q.send("\x01x")
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait()
    q.close()
    host.close()
