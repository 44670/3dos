// SPDX-License-Identifier: GPL-3.0-only
use super::{CLOSED, INVALID, Net, Phase, online};
use smoltcp::socket::tcp;

const IN: u16 = 1;
const OUT: u16 = 4;
const ERR: u16 = 8;
const HUP: u16 = 16;
const NVAL: u16 = 32;

#[repr(C)]
pub struct PollFd {
    fd: i32,
    events: u16,
    revents: u16,
    error: i32,
}

impl PollFd {
    fn reset(&mut self) {
        self.revents = 0;
        self.error = 0;
    }

    fn check(&mut self, net: &Net) {
        if self.fd < 0 {
            return;
        }
        if let Ok(i) = net.udp_index(self.fd) {
            let udp = net.datagram(i);
            if udp.can_recv() {
                self.revents |= self.events & IN;
            }
            if net.iface.ipv4_addr().is_some() && udp.can_send() {
                self.revents |= self.events & OUT;
            }
            return;
        }
        let Ok(i) = net.tcp_index(self.fd) else {
            self.revents = NVAL;
            self.error = INVALID;
            return;
        };
        match net.clients[i].phase {
            Phase::Failed(err) => {
                self.revents = ERR;
                self.error = err;
            }
            Phase::Open => {
                let tcp = net.sockets.get::<tcp::Socket>(net.handles[i]);
                if tcp.can_send() {
                    self.revents |= self.events & OUT;
                }
                // A FIN can arrive with unread bytes. Preserve readability
                // until the caller has drained them and observed EOF.
                if tcp.can_recv() || tcp.state() == tcp::State::CloseWait {
                    self.revents |= self.events & IN;
                }
                if tcp.state() == tcp::State::CloseWait {
                    self.revents |= HUP;
                } else if tcp.state() == tcp::State::Closed {
                    self.revents |= ERR | HUP;
                    self.error = CLOSED;
                }
            }
            _ => {}
        }
    }
}

/// # Safety
/// For positive count, fds must point to that many initialized, aligned C
/// poll records exclusively owned by the caller until this call returns.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_net_poll(fds: *mut PollFd, count: i32, ms: i32) -> i32 {
    if count < 0
        || ms < -1
        || count as usize > isize::MAX as usize / size_of::<PollFd>()
        || (count > 0 && (fds.is_null() || !fds.is_aligned()))
    {
        return INVALID;
    }
    let entries = if count == 0 {
        &mut []
    } else {
        unsafe { core::slice::from_raw_parts_mut(fds, count as usize) }
    };
    for p in &mut *entries {
        p.reset();
    }
    online(|net| {
        let end = (ms >= 0).then(|| net.deadline(ms as u32));
        loop {
            net.tick()?;
            let mut ready = 0;
            for p in &mut *entries {
                p.check(net);
                ready += i32::from(p.revents != 0);
            }
            if ready > 0 || end.is_some_and(|e| net.clock.now() >= e) {
                return Ok(ready);
            }
        }
    })
}
