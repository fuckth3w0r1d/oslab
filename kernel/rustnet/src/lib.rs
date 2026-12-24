#![cfg_attr(target_os = "none", no_std)]
mod tcp;
mod tcp_state;

#[cfg(target_os = "none")]
extern "C" {
    fn net_rust_panic() -> !;
    fn net_rust_probe_mark(value: u32) -> u32;
}

#[cfg(target_os = "none")]
#[panic_handler]
fn panic_handler(_: &core::panic::PanicInfo<'_>) -> ! {
    unsafe { net_rust_panic() }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct UdpMeta {
    pub src: u32,
    pub offset: u32,
    pub len: u32,
    pub sport: u16,
    pub dport: u16,
}

#[derive(Clone, Copy)]
struct Ipv4<'a> {
    header: &'a [u8],
    payload: &'a [u8],
}

fn be16(b: &[u8]) -> u16 {
    u16::from_be_bytes([b[0], b[1]])
}

fn be32(b: &[u8]) -> u32 {
    u32::from_be_bytes([b[0], b[1], b[2], b[3]])
}

fn sum16(bytes: &[u8]) -> u32 {
    let mut sum = 0u32;
    let mut chunks = bytes.chunks_exact(2);
    for pair in &mut chunks {
        sum += u32::from(be16(pair));
        sum = (sum & 0xffff) + (sum >> 16);
    }
    if let [last] = chunks.remainder() {
        sum += u32::from(*last) << 8;
    }
    sum
}

fn finish(mut sum: u32) -> u16 {
    while sum >> 16 != 0 {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    !(sum as u16)
}

pub fn checksum(bytes: &[u8]) -> u16 {
    finish(sum16(bytes))
}

fn ipv4(frame: &[u8]) -> Option<Ipv4<'_>> {
    if frame.len() < 34 || be16(&frame[12..14]) != 0x0800 {
        return None;
    }
    let ip = &frame[14..];
    let ihl = usize::from(ip[0] & 0xf) * 4;
    if ip[0] >> 4 != 4 || ihl < 20 || ihl > ip.len() {
        return None;
    }
    let total = usize::from(be16(&ip[2..4]));
    if total < ihl || total > ip.len() ||
        be16(&ip[6..8]) & 0x3fff != 0 ||
        checksum(&ip[..ihl]) != 0 {
        return None;
    }
    Some(Ipv4 { header: &ip[..ihl], payload: &ip[ihl..total] })
}

pub fn parse_udp(frame: &[u8]) -> Option<UdpMeta> {
    let ip = ipv4(frame)?;
    if ip.header[9] != 17 || ip.payload.len() < 8 {
        return None;
    }
    let ulen = usize::from(be16(&ip.payload[4..6]));
    if ulen < 8 || ulen > ip.payload.len() {
        return None;
    }
    let udp = &ip.payload[..ulen];
    if be16(&udp[6..8]) != 0 {
        // pseudoheader: src/dst, 0, protocol 17, udp length
        let pseudo = sum16(&ip.header[12..20]) + 17 + ulen as u32;
        if finish(pseudo + sum16(udp)) != 0 {
            return None;
        }
    }
    Some(UdpMeta {
        src: be32(&ip.header[12..16]),
        offset: (14 + ip.header.len() + 8) as u32,
        len: (ulen - 8) as u32,
        sport: be16(&udp[..2]),
        dport: be16(&udp[2..4]),
    })
}

pub fn icmp_reply(frame: &[u8], local_ip: u32, out: &mut [u8]) -> Option<usize> {
    let ip = ipv4(frame)?;
    if ip.header.len() != 20 ||
        frame[0] & 1 != 0 ||
        ip.header[9] != 1 ||
        be32(&ip.header[16..20]) != local_ip ||
        ip.payload.len() < 8 ||
        ip.payload[0] != 8 || ip.payload[1] != 0 ||
        checksum(ip.payload) != 0 {
        return None;
    }
    let n = 14 + 20 + ip.payload.len();
    if out.len() < n {
        return None;
    }
    out[..n].copy_from_slice(&frame[..n]);
    out[..6].copy_from_slice(&frame[6..12]);
    out[6..12].copy_from_slice(&frame[..6]);
    out[26..30].copy_from_slice(&frame[30..34]);
    out[30..34].copy_from_slice(&frame[26..30]);
    out[22] = 64;
    out[24..26].fill(0);
    let ip_sum = checksum(&out[14..34]);
    out[24..26].copy_from_slice(&ip_sum.to_be_bytes());
    out[34] = 0;
    out[36..38].fill(0);
    let icmp_sum = checksum(&out[34..n]);
    out[36..38].copy_from_slice(&icmp_sum.to_be_bytes());
    Some(n)
}

pub fn arp_reply(frame: &[u8], local_ip: u32, mac: &[u8; 6],
                 out: &mut [u8]) -> Option<usize> {
    if frame.len() < 42 || out.len() < 42 ||
        be16(&frame[12..14]) != 0x0806 ||
        frame[14..22] != [0, 1, 8, 0, 6, 4, 0, 1] ||
        be32(&frame[38..42]) != local_ip ||
        frame[22..28] != frame[6..12] {
        return None;
    }
    out[..42].copy_from_slice(&frame[..42]);
    out[..6].copy_from_slice(&frame[6..12]);
    out[6..12].copy_from_slice(mac);
    out[20..22].copy_from_slice(&2u16.to_be_bytes());
    out[22..28].copy_from_slice(mac);
    out[28..32].copy_from_slice(&local_ip.to_be_bytes());
    out[32..38].copy_from_slice(&frame[22..28]);
    out[38..42].copy_from_slice(&frame[28..32]);
    Some(42)
}

#[no_mangle]
pub extern "C" fn rustnet_probe(x: u32) -> u32 {
    let n = x.wrapping_add(1);
    #[cfg(target_os = "none")]
    { unsafe { net_rust_probe_mark(n) } }
    #[cfg(not(target_os = "none"))]
    { n }
}

// caller provides valid kernel buffers; frame is read-only;
// meta is writable and aligned; pointers must not alias.
#[no_mangle]
pub unsafe extern "C" fn rustnet_udp_parse(frame: *const u8, len: u32,
                                           meta: *mut UdpMeta) -> i32 {
    if frame.is_null() || meta.is_null() || len > 4096 {
        return -1;
    }
    match parse_udp(core::slice::from_raw_parts(frame, len as usize)) {
        Some(m) => { core::ptr::write(meta, m); 0 }
        None => -1,
    }
}

// frame and out must be distinct kernel buffers of the supplied sizes.
#[no_mangle]
pub unsafe extern "C" fn rustnet_icmp_reply(frame: *const u8, len: u32,
    local_ip: u32, out: *mut u8, cap: u32) -> i32 {
    if frame.is_null() || out.is_null() || len > 4096 || cap > 4096 {
        return -1;
    }
    let rx = core::slice::from_raw_parts(frame, len as usize);
    let tx = core::slice::from_raw_parts_mut(out, cap as usize);
    icmp_reply(rx, local_ip, tx).map_or(-1, |n| n as i32)
}

#[no_mangle]
pub unsafe extern "C" fn rustnet_arp_reply(frame: *const u8, len: u32,
    local_ip: u32, mac: *const u8, out: *mut u8, cap: u32) -> i32 {
    if frame.is_null() || mac.is_null() || out.is_null() || len > 4096 || cap > 4096 {
        return -1;
    }
    let mac = &*(mac as *const [u8; 6]);
    let rx = core::slice::from_raw_parts(frame, len as usize);
    let tx = core::slice::from_raw_parts_mut(out, cap as usize);
    arp_reply(rx, local_ip, mac, tx).map_or(-1, |n| n as i32)
}

// C passes initialized slices confined to one page. Return host byte order.
#[no_mangle]
pub unsafe extern "C" fn rustnet_checksum(data: *const u8, len: u32) -> u16 {
    if data.is_null() || len > 4096 { return 0; }
    checksum(core::slice::from_raw_parts(data, len as usize))
}

#[no_mangle]
pub unsafe extern "C" fn rustnet_udp_sum(data: *const u8, len: u32) -> u16 {
    if data.is_null() || !(42..=1514).contains(&len) { return 0; }
    let f = core::slice::from_raw_parts(data, len as usize);
    let c = finish(sum16(&f[26..34]) + 17 + len - 34 + sum16(&f[34..]));
    if c == 0 { 0xffff } else { c }
}

#[no_mangle]
pub unsafe extern "C" fn rustnet_echo_match(data: *const u8, len: u32, src: u32,
    dst: u32, id: u16, seq: u16) -> i32 {
    if data.is_null() || len > 4096 { return 0; }
    let Some(ip) = ipv4(core::slice::from_raw_parts(data, len as usize)) else { return 0; };
    let p = ip.payload;
    (ip.header[9] == 1 && be32(&ip.header[12..]) == src && be32(&ip.header[16..]) == dst
        && p.len() == 11 && p[..2] == [0, 0] && checksum(p) == 0
        && be16(&p[4..]) == id && be16(&p[6..]) == seq && &p[8..] == b"abc") as i32
}

#[cfg(test)]
mod tests {
    use super::*;

    fn udp_frame() -> [u8; 45] {
        let mut f = [0u8; 45];
        f[12] = 8;
        f[14] = 0x45;
        f[17] = 31;
        f[22] = 64;
        f[23] = 17;
        f[26..30].copy_from_slice(&[10, 0, 2, 2]);
        f[30..34].copy_from_slice(&[10, 0, 2, 15]);
        f[34..36].copy_from_slice(&12345u16.to_be_bytes());
        f[36..38].copy_from_slice(&2000u16.to_be_bytes());
        f[38..40].copy_from_slice(&11u16.to_be_bytes());
        f[42..45].copy_from_slice(b"abc");
        let c = checksum(&f[14..34]);
        f[24..26].copy_from_slice(&c.to_be_bytes());
        f
    }

    #[test]
    fn sums() {
        assert_eq!(checksum(&[0, 1]), 0xfffe);
        assert_eq!(checksum(&[0, 1, 2]), 0xfdfe);
        assert_eq!(checksum(&[255, 255, 0, 1]), 0xfffe);
    }

    #[test]
    fn udp_valid_and_bad() {
        let mut f = udp_frame();
        let m = parse_udp(&f).unwrap();
        assert_eq!((m.src,m.sport,m.dport,m.offset,m.len),
                   (0x0a000202,12345,2000,42,3));
        assert!(parse_udp(&f[..44]).is_none());
        f[40] = 1; // invalid non-zero checksum
        assert!(parse_udp(&f).is_none());
        f[40] = 0;
        let c = finish(sum16(&f[26..34]) + 17 + 11 + sum16(&f[34..]));
        f[40..42].copy_from_slice(&c.to_be_bytes());
        assert!(parse_udp(&f).is_some());
        f[44] ^= 1;
        assert!(parse_udp(&f).is_none());
    }

    #[test]
    fn echo() {
        let mut f = udp_frame();
        f[0..6].copy_from_slice(&[0x52,0x54,0,0x12,0x34,0x56]);
        f[6..12].copy_from_slice(&[0x52,0x55,10,0,2,2]);
        f[23] = 1;
        f[24..26].fill(0);
        let c = checksum(&f[14..34]);
        f[24..26].copy_from_slice(&c.to_be_bytes());
        f[34..42].copy_from_slice(&[8,0,0,0,0x12,0x34,0,7]);
        let c = checksum(&f[34..]);
        f[36..38].copy_from_slice(&c.to_be_bytes());
        let mut out = [0u8; 64];
        assert_eq!(icmp_reply(&f, 0x0a00020f, &mut out), Some(45));
        assert_eq!(out[34], 0);
        assert_eq!(&out[38..45], &f[38..45]);
        assert_eq!(checksum(&out[14..34]), 0);
        assert_eq!(checksum(&out[34..45]), 0);
    }

    #[test]
    fn arp() {
        let mut f = [0u8;42];
        f[0..6].fill(255);
        f[6..12].copy_from_slice(&[2,3,4,5,6,7]);
        f[12..22].copy_from_slice(&[8,6,0,1,8,0,6,4,0,1]);
        f[22..28].copy_from_slice(&[2,3,4,5,6,7]);
        f[28..32].copy_from_slice(&[10,0,2,2]);
        f[38..42].copy_from_slice(&[10,0,2,15]);
        let mut out = [0u8;42];
        assert_eq!(arp_reply(&f, 0x0a00020f, &[2,2,3,4,5,6], &mut out),Some(42));
        assert_eq!(&out[20..22], &[0,2]);
        assert_eq!(&out[32..38], &f[22..28]);
        assert_eq!(&out[38..42], &f[28..32]);
    }
}
