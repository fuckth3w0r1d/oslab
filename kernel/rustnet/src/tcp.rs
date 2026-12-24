//! Stateless on-wire checks. All metadata crossing the ABI is host order.
use super::{be16, be32, finish, ipv4, sum16};

#[repr(C)]
#[derive(Default, Copy, Clone)]
pub struct Segment {
    pub src: u32,
    pub seq: u32,
    pub ack: u32,
    pub offset: u32,
    pub len: u32,
    pub flags: u32,
    pub window: u32,
    pub mss: u32,
    pub sport: u16,
    pub dport: u16,
}

fn tcp_sum(addrs: &[u8], bytes: &[u8]) -> u16 {
    finish(sum16(addrs) + 6 + bytes.len() as u32 + sum16(bytes))
}

fn parse(frame: &[u8], dst: u32) -> Option<Segment> {
    let ip = ipv4(frame)?;
    let t = ip.payload;
    if ip.header[9] != 6
        || be32(&ip.header[16..]) != dst
        || t.len() < 20
        || tcp_sum(&ip.header[12..20], t) != 0
    {
        return None;
    }
    let h = usize::from(t[12] >> 4) * 4;
    if h < 20 || h > t.len() || t[13] & 3 == 3 || be16(t) == 0 || be16(&t[2..]) == 0 {
        return None;
    }
    let mut mss = 512;
    let mut i = 20;
    while i < h {
        match t[i] {
            0 => break,
            1 => i += 1,
            kind => {
                if i + 1 >= h {
                    return None;
                }
                let n = t[i + 1] as usize;
                if n < 2 || i + n > h {
                    return None;
                }
                if kind == 2 && t[13] & 2 != 0 {
                    if n != 4 {
                        return None;
                    }
                    mss = u32::from(be16(&t[i + 2..])).min(512);
                    if mss == 0 {
                        return None;
                    }
                }
                i += n;
            }
        }
    }
    Some(Segment {
        src: be32(&ip.header[12..]),
        seq: be32(&t[4..]),
        ack: be32(&t[8..]),
        offset: (14 + ip.header.len() + h) as u32,
        len: (t.len() - h) as u32,
        flags: t[13] as u32,
        window: be16(&t[14..]) as u32,
        mss,
        sport: be16(t),
        dport: be16(&t[2..]),
    })
}

// The caller owns one initialized frame and a separate, aligned output.
#[no_mangle]
pub unsafe extern "C" fn rust_tcp_parse(f: *const u8, n: u32, dst: u32, out: *mut Segment) -> i32 {
    if f.is_null() || out.is_null() || n > 4096 {
        return -1;
    }
    match parse(core::slice::from_raw_parts(f, n as usize), dst) {
        Some(s) => {
            out.write(s);
            0
        }
        None => -1,
    }
}

// Outgoing frames always have a 20-byte IPv4 header.
#[no_mangle]
pub unsafe extern "C" fn rust_tcp_sum(f: *const u8, n: u32) -> u16 {
    if f.is_null() || !(54..=1514).contains(&n) {
        return 0;
    }
    let b = core::slice::from_raw_parts(f, n as usize);
    tcp_sum(&b[26..34], &b[34..])
}

#[test]
fn wire_options_and_corruption() {
    let mut f = [0u8; 58];
    f[12] = 8;
    f[14] = 0x45;
    f[17] = 44;
    f[23] = 6;
    f[35] = 1;
    f[37] = 2;
    f[46] = 0x60;
    f[47] = 2;
    f[54..].copy_from_slice(&[2, 4, 1, 0]);
    let c = super::checksum(&f[14..34]);
    f[24..26].copy_from_slice(&c.to_be_bytes());
    let c = tcp_sum(&f[26..34], &f[34..]);
    f[50..52].copy_from_slice(&c.to_be_bytes());
    assert_eq!(parse(&f, 0).unwrap().mss, 256);
    f[57] ^= 1;
    assert!(parse(&f, 0).is_none());
    f[55] = 9;
    f[50..52].fill(0);
    let c = tcp_sum(&f[26..34], &f[34..]);
    f[50..52].copy_from_slice(&c.to_be_bytes());
    assert!(parse(&f, 0).is_none());
}
