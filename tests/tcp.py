"""Run from xv6 root. One QEMU instance and a loopback Ubuntu peer."""
import socket, subprocess, sys, time
import pexpect

cpu = int(sys.argv[1]) if len(sys.argv) > 1 else 3
assert cpu in (1,3)
subprocess.run(["make","-s","kernel/kernel","fs.img"],check=True)
q = pexpect.spawn("make",["-s","qemu",f"CPUS={cpu}"],encoding="utf8",timeout=10)
q.logfile_read = sys.stdout

def expect(text):
    assert q.expect_exact([text,"panic:","tcptest failed","stream error"]) == 0, text

def command(line, answer):
    q.sendline(line)
    expect(answer)
    expect("$ ")

def readn(s, n):
    out = bytearray()
    while len(out) < n:
        part = s.recv(n-len(out))
        assert part, len(out)
        out.extend(part)
    return bytes(out)

def http(path, status, content):
    out = subprocess.check_output(["curl","--noproxy","*","--max-time","5","-si",
                                   "http://127.0.0.1:18080"+path])
    print(out.decode())
    header, body = out.split(b"\r\n\r\n")
    assert header.startswith(b"HTTP/1.0 "+status)
    assert b"Content-Length: "+str(len(body)).encode()+b"\r\n" in header
    assert body == content

try:
    print("TCP integration CPUS =",cpu)
    expect("$ ")
    command("tcptest","fork, kill and exit OK")
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as u:
        u.settimeout(5)
        u.bind(("127.0.0.1",9000))
        q.sendline("udpclient")
        data,addr = u.recvfrom(512)
        assert data == b"hello\0xv6\0"
        u.sendto(data,addr)
        expect("udpclient OK")
        expect("$ ")
    with socket.create_server(("127.0.0.1",9000)) as listener:
        listener.settimeout(5)
        q.sendline("tcpclient 9000 4096")
        with listener.accept()[0] as c:
            c.settimeout(5)
            for j in range(4):
                b=readn(c,1024)
                assert b==bytes((37*i+i//256)%256 for i in range(j*1024,(j+1)*1024))
                c.sendall(b)
            assert c.recv(1)==b""
        expect("tcpclient 4096 bytes OK")
        expect("$ ")
    q.sendline("tcpecho 9000 35")
    expect("tcpecho ready 9000")
    for j,n in enumerate([1,511,512,513,4096]+[31]*30):
        with socket.create_connection(("127.0.0.1",19000),timeout=6) as c:
            data=bytes((i*29+j)%256 for i in range(n))
            c.sendall(data)
            assert readn(c,n)==data
            c.shutdown(socket.SHUT_WR)
            assert c.recv(1)==b""
        expect(f"echo {j+1} bytes={n} EOF")
    expect("$ ")
    print("PASS echo 1/511/512/513/4096 bytes + 30 reconnects")
    q.sendline("httpd 8080 5")
    expect("httpd ready 8080")
    print()
    http("/",b"200",b"hello from xv6\n")
    http("/not-found",b"404",b"not found\n")
    for request, code in [(b"BAD\r\n\r\n",b"400"),
                          (b"GET / HTTP/1.0\r\nX: "+b"a"*1024+b"\r\n\r\n",b"431")]:
        with socket.create_connection(("127.0.0.1",18080),timeout=5) as c:
            c.sendall(request)
            assert readn(c,12)==b"HTTP/1.0 "+code
            while c.recv(256): pass
    http("/",b"200",b"hello from xv6\n")
    expect("$ ")
    print("PASS HTTP 200/404/400/431/200, Content-Length and body")
    command("netstat","tcp slots=")
    time.sleep(2.6)
    command("netstat","tcp slots=0/48")
    q.sendline("tcpecho 8080 1")
    expect("tcpecho ready 8080")
    with socket.create_connection(("127.0.0.1",18080),timeout=6) as c:
        c.sendall(b"xv6")
        c.shutdown(socket.SHUT_WR)
        assert readn(c,3)==b"xv6" and not c.recv(1)
    expect("echo 1 bytes=3 EOF")
    expect("$ ")
    print("PASS 8080 echo after HTTP, client half-close")
    command("netstat","tcp slots=0/48")
    print("PASS TCP integration CPUS =",cpu)
finally:
    if q.isalive():
        q.send("\x01x")
        q.expect(pexpect.EOF,timeout=5)
    q.close()
