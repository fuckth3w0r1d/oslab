"""A private socketpair peer for reproducible TCP state-machine tests."""
import os, pty, socket, struct, subprocess, sys, time
from pexpect.fdpexpect import fdspawn

cpu = int(sys.argv[1]) if len(sys.argv) > 1 else 3
assert cpu in (1,3)
subprocess.run(["make","-s","kernel/kernel","fs.img"], check=True)
pack = struct.pack
guest, peer = bytes.fromhex("525400123456"), bytes.fromhex("52550a000202")
ip, dst = socket.inet_aton("10.0.2.2"), socket.inet_aton("10.0.2.15")
host, nic = socket.socketpair()
host.settimeout(4)
args = subprocess.check_output(["make","-sn","qemu",f"CPUS={cpu}"],text=True).splitlines()[-1].split()
args[args.index("-netdev")+1] = f"socket,id=net0,fd={nic.fileno()}"
args[args.index("-object")+1] = f"filter-dump,id=test,netdev=net0,file=tcp-link{cpu}.pcap"
master, slave = pty.openpty()
proc = subprocess.Popen(args, stdin=slave, stdout=slave, stderr=slave, pass_fds=(nic.fileno(),))
os.close(slave)
nic.close()
q = fdspawn(master, encoding="utf8",timeout=8)
q.logfile_read = sys.stdout

def expect(s):
    assert q.expect_exact([s,"panic:","tcptest failed"])==0, s

def check(b):
    b += bytes(len(b)%2)
    n = sum(x[0] for x in struct.iter_unpack("!H",b))
    while n>65535:
        n = (n&65535)+(n>>16)
    return 65535-n

def send(f):
    host.sendall(pack("!I",len(f))+f)

def read():
    n, = struct.unpack("!I",host.recv(4,socket.MSG_WAITALL))
    f = host.recv(n,socket.MSG_WAITALL)
    assert f[:12]==peer+guest and f[26:34]==dst+ip and check(f[14:34])==0
    t=f[34:]
    assert check(dst+ip+pack("!HH",6,len(t))+t)==0
    a,b,s,k,off,flags,w=struct.unpack("!HHIIBBH",t[:16])
    return a,b,s,k,flags,w,t[off>>4<<2:]

def packet(a,b,s,k,flags=16,data=b"",win=4096,corrupt=False):
    t=pack("!HHIIBBHHH",a,b,s,k,80,flags,win,0,0)+data
    c=check(ip+dst+pack("!HH",6,len(t))+t)
    t=t[:16]+pack("!H",c^int(corrupt))+t[18:]
    h=pack("!BBHHHBBH",69,0,len(t)+20,0,0,64,6,0)+ip+dst
    send(guest+peer+b"\x08\x00"+h[:10]+pack("!H",check(h))+h[12:]+t)

def handshake(port,seq):
    packet(port,8080,seq,0,2)
    a,b,s,k,flags,w,data=read()
    assert (a,b,k,flags,w,data)==(8080,port,seq+1,18,2048,b"")
    packet(port,8080,k,s+1)
    return k,s+1

def reply():
    for i in range(12):
        a,b,s,k,f,w,data=read()
        if data or f&1:
            return s,k,f,data
    raise AssertionError("no TCP data or FIN")

def close_peer(port,x,y):
    packet(port,8080,x,y,17)
    s,k,f,data=reply()
    assert (s,k,f,data)==(y,x+1,17,b"")
    packet(port,8080,x+1,y+1)

def drop(port,what):
    x,y=handshake(port,10000+port)
    body=b"\x00xv6"+bytes(range(32))
    # Out of order, corrupt and beyond snd_nxt. None may enter the stream.
    packet(port,8080,x+3,y,24,b"late")
    assert read()[3]==x
    packet(port,8080,x,y,24,b"bad",corrupt=True)
    packet(port,8080,x,y+300,24,b"future")
    assert read()[3]==x
    packet(port,8080,x,y,24,body)
    first=reply()
    assert first==(y,x+len(body),24,body)
    start=time.monotonic()
    # Only the ACK-loss case delivers the original to the receiving app.
    delivered=bytearray(body if what=="ACK" else b"")
    packet(port,8080,x,y,24,body)
    assert read()[3]==x+len(body)
    again=reply()
    assert again==first
    if not delivered: delivered.extend(again[-1])
    assert delivered==body
    print(f"\nDROP {what}: seq={y} ack={first[1]} retry_seq={again[0]} dt={time.monotonic()-start:.3f}s")
    print(f"identical retransmission, application bytes={len(delivered)}")
    packet(port,8080,x+len(body),y+len(body))
    close_peer(port,x+len(body),y+len(body))

try:
    print("isolated TCP CPUS =",cpu)
    expect("$ ")
    send(guest+peer+pack("!HHHBBH",2054,1,2048,6,4,2)+peer+ip+guest+dst)
    time.sleep(.15)
    q.sendline("tcpclient 9000 1")
    syn=read()
    assert syn[4]==2
    for i in range(5): assert read()==syn
    expect("tcpclient: connect failed")
    expect("$ ")
    print("PASS no response: SYN + 5 retries, bounded failure")
    q.sendline("tcpclient 9000 1")
    a,b,s,k,f,w,data=read()
    packet(b,a,0,s+1,20)
    expect("tcpclient: connect failed")
    expect("$ ")
    print("PASS matching RST")
    q.sendline("tcpecho 8080 2")
    expect("tcpecho ready 8080")
    drop(34001,"DATA")
    expect("echo 1 bytes=36 EOF")
    drop(34002,"ACK")
    expect("echo 2 bytes=36 EOF")
    expect("$ ")
    q.sendline("tcptest window")
    expect("window ready")
    print()
    x,y=handshake(34003,40000)
    for i in range(4):
        packet(34003,8080,x,y,24,bytes(range(256))*2,win=0)
        x+=512
        r=read()
        assert r[3]==x and r[5]==1536-512*i
        print(f"rx advertised window={r[5]}")
    assert read()[5]==2048
    import select
    assert not select.select([host],[],[],.2)[0]
    packet(34003,8080,x,y,win=1)
    assert reply()==(y,x,24,b"O")
    packet(34003,8080,x,y+1,win=1)
    assert reply()==(y+1,x,24,b"K")
    close_peer(34003,x,y+2)
    expect("window OK")
    expect("$ ")
    print("PASS window 0 -> 2048, peer 0 -> 1, no overrun")
    q.sendline("netstat")
    expect("tcp slots=0/48 retries=7 failed=2 invalid=2")
    expect("$ ")
    print("PASS TCP loss, duplicate suppression, invalid ACK/checksum and cleanup")
finally:
    if proc.poll() is None:
        q.send("\x01x")
        try: proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait()
    q.close()
    host.close()
