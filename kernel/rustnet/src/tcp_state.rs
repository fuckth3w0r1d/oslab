//! One outstanding segment per direction. The C owner serializes all calls.
use super::tcp::Segment;

const SYN_SENT: u32 = 3;
const SYN_RCVD: u32 = 4;
const OPEN: u32 = 5;
const CLOSE_WAIT: u32 = 6;
const FIN_WAIT1: u32 = 7;
const FIN_WAIT2: u32 = 8;
const CLOSING: u32 = 9;
const LAST_ACK: u32 = 10;
const TIME_WAIT: u32 = 11;
const FAILED: u32 = 12;
const FIN: u32 = 1;
const SYN: u32 = 2;
const RST: u32 = 4;
const ACK: u32 = 16;
// actions for the page / socket owner
const REPLY: u32 = 1;
const APPEND: u32 = 2;
const RESEND: u32 = 4;
const RELEASE: u32 = 8;
const CHANGED: u32 = 16;

#[repr(C)]
#[derive(Default)]
pub struct State {
    state: u32,
    una: u32,
    nxt: u32,
    rcv: u32,
    window: u32,
    mss: u32,
}

fn step(c: &mut State, s: &Segment, space: u32) -> u32 {
    let f = s.flags;
    if c.state == TIME_WAIT {
        return if f & FIN != 0 { REPLY } else { 0 };
    }
    if f & RST != 0 {
        let valid = if c.state == SYN_SENT {
            f & ACK != 0 && s.ack == c.nxt
        } else {
            s.seq == c.rcv
        };
        if valid {
            c.state = FAILED;
            return CHANGED;
        }
        return 0;
    }
    if c.state == SYN_SENT {
        if f & (SYN | ACK) != SYN | ACK || s.ack != c.nxt {
            return 0;
        }
        c.rcv = s.seq.wrapping_add(1);
        c.una = s.ack;
        c.mss = s.mss;
        c.window = s.window;
        c.state = OPEN;
        return REPLY | CHANGED;
    }
    if c.state == SYN_RCVD {
        if f & SYN != 0 && s.seq.wrapping_add(1) == c.rcv {
            return RESEND;
        }
        if f & ACK == 0 || s.ack != c.nxt || s.seq != c.rcv || f & SYN != 0 {
            return 0;
        }
        c.state = OPEN;
    }
    if s.seq != c.rcv || f & SYN != 0 {
        return REPLY;
    }
    if f & ACK == 0 {
        return 0;
    }
    // The forward distance in the modular sequence space cannot exceed flight.
    if s.ack.wrapping_sub(c.una) > c.nxt.wrapping_sub(c.una) {
        return REPLY;
    }
    c.window = s.window;
    if s.ack == c.nxt {
        c.una = c.nxt;
        match c.state {
            FIN_WAIT1 => c.state = FIN_WAIT2,
            CLOSING => c.state = TIME_WAIT,
            LAST_ACK => return RELEASE,
            _ => (),
        }
    }
    let mut a = CHANGED;
    if s.len != 0 || f & FIN != 0 {
        a |= REPLY;
        if !matches!(c.state, OPEN | FIN_WAIT1 | FIN_WAIT2) || s.len > space {
            return a;
        }
        if s.len != 0 {
            c.rcv = c.rcv.wrapping_add(s.len);
            a |= APPEND;
        }
        if f & FIN != 0 {
            c.rcv = c.rcv.wrapping_add(1);
            c.state = match c.state {
                OPEN => CLOSE_WAIT,
                FIN_WAIT1 => CLOSING,
                _ => TIME_WAIT,
            };
        }
    }
    a
}

#[no_mangle]
pub extern "C" fn rust_tcp_step(c: &mut State, s: &Segment, space: u32) -> u32 {
    step(c, s, space)
}

// 4 ticks RTO, up to five retries. Timers also wrap at 2^32.
#[no_mangle]
pub extern "C" fn rust_tcp_timer(now: u32, sent: u32, retries: u32) -> u32 {
    if now.wrapping_sub(sent) < 4 {
        0
    } else if retries < 5 {
        RESEND
    } else {
        RELEASE
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn wrap_window_duplicate_and_fin() {
        let mut c = State {
            state: OPEN,
            una: u32::MAX,
            nxt: 2,
            rcv: u32::MAX,
            ..Default::default()
        };
        let mut s = Segment {
            seq: u32::MAX,
            ack: 3,
            flags: ACK,
            len: 4,
            ..Default::default()
        };
        assert_eq!(step(&mut c, &s, 8), REPLY);
        assert_eq!(c.una, u32::MAX);
        s.ack = 2;
        assert_eq!(step(&mut c, &s, 3) & APPEND, 0);
        assert_eq!(step(&mut c, &s, 4) & APPEND, APPEND);
        assert_eq!(c.rcv, 3);
        assert_eq!(step(&mut c, &s, 8), REPLY);
        s.seq = 3;
        s.flags |= FIN;
        s.len = 0;
        step(&mut c, &s, 8);
        assert_eq!((c.state, c.rcv), (CLOSE_WAIT, 4));
    }
    #[test]
    fn timer_loss_and_reset() {
        assert_eq!(rust_tcp_timer(0, u32::MAX - 2, 0), 0);
        assert_eq!(rust_tcp_timer(1, u32::MAX - 2, 0), RESEND);
        assert_eq!(rust_tcp_timer(9, 5, 5), RELEASE);
        let mut c = State {
            state: SYN_SENT,
            nxt: 45,
            ..Default::default()
        };
        let mut s = Segment {
            flags: RST | ACK,
            ack: 46,
            ..Default::default()
        };
        assert_eq!(step(&mut c, &s, 8), 0);
        s.ack = 45;
        step(&mut c, &s, 8);
        assert_eq!(c.state, FAILED);
    }
}
