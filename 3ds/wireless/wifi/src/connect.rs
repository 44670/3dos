// SPDX-License-Identifier: GPL-3.0-only
// A slot owns its DNS query until completion, cancellation or timeout.
// The blocking and polled APIs both advance these slots from Net::tick.
use super::{BUSY, CLOSED, COUNT, INVALID, NEXT, Net, RESOLVE, TIMEOUT};
use core::sync::atomic::Ordering;
use smoltcp::{
    socket::{dns, tcp},
    time::Instant,
    wire::{DnsQueryType, IpAddress, Ipv4Address},
};

#[derive(Clone, Copy)]
pub(super) enum Phase {
    Idle,
    Address,
    Lookup(dns::QueryHandle),
    Handshake,
    Open,
    Closing,
    Failed(i32),
}

pub(super) struct Client {
    pub id: i32,
    pub phase: Phase,
    host: [u8; 253],
    len: u8,
    port: u16,
    expires: Instant,
}

impl Client {
    pub const EMPTY: Self = Self {
        id: 0,
        phase: Phase::Idle,
        host: [0; 253],
        len: 0,
        port: 0,
        expires: Instant::ZERO,
    };
}

impl Net {
    pub(super) fn resolve(&mut self, host: &str, out: &mut [u32], ms: u32) -> Result<usize, i32> {
        if let Ok(ip) = host.parse::<Ipv4Address>() {
            out[0] = u32::from_ne_bytes(ip.octets());
            return Ok(1);
        }
        let name = host.strip_suffix('.').unwrap_or(host);
        if name.len() > 253
            || name.split('.').any(|label| {
                label.is_empty()
                    || label.len() > 63
                    || !label
                        .bytes()
                        .all(|c| c.is_ascii_alphanumeric() || matches!(c, b'-' | b'_'))
            })
        {
            return Err(INVALID);
        }
        let end = self.deadline(ms);
        while self.iface.ipv4_addr().is_none() {
            self.tick()?;
            if self.clock.now() >= end {
                return Err(TIMEOUT);
            }
        }
        if !self.have_dns {
            return Err(RESOLVE);
        }
        let query = self
            .sockets
            .get_mut::<dns::Socket>(self.dns)
            .start_query(self.iface.context(), name, DnsQueryType::A)
            .map_err(|e| match e {
                dns::StartQueryError::NoFreeSlot => BUSY,
                _ => INVALID,
            })?;
        loop {
            let result = self.tick();
            let dns = self.sockets.get_mut::<dns::Socket>(self.dns);
            if result.is_err() || self.clock.now() >= end {
                dns.cancel_query(query);
                return Err(result.err().unwrap_or(TIMEOUT));
            }
            // get_query_result consumes the handle on either terminal result.
            match dns.get_query_result(query) {
                Err(dns::GetQueryResultError::Pending) => continue,
                Err(dns::GetQueryResultError::Failed) => return Err(RESOLVE),
                Ok(ips) => {
                    let mut count = 0;
                    for IpAddress::Ipv4(ip) in ips {
                        let word = u32::from_ne_bytes(ip.octets());
                        if !out[..count].contains(&word) {
                            out[count] = word;
                            count += 1;
                            if count == out.len() {
                                break;
                            }
                        }
                    }
                    return if count == 0 { Err(RESOLVE) } else { Ok(count) };
                }
            }
        }
    }

    pub(super) fn index(&self, fd: i32) -> Result<usize, i32> {
        self.clients
            .iter()
            .position(|c| fd > 0 && c.id == fd)
            .ok_or(INVALID)
    }

    pub(super) fn begin(&mut self, host: &str, port: u16, ms: u32) -> Result<usize, i32> {
        // Only IPv4 literals and DNS names are accepted. Reject IPv6
        // literals and host:port pairs before allocating a DNS query.
        if host.is_empty() || host.len() > 253 || host.contains(':') || port == 0 || ms == 0 {
            return Err(INVALID);
        }
        let i = (0..COUNT)
            .find(|&i| {
                self.clients[i].id == 0
                    && !self.sockets.get::<tcp::Socket>(self.handles[i]).is_open()
            })
            .ok_or(BUSY)?;
        // Do not reuse a live handle even if the counter wrapped.
        let id = loop {
            let n = NEXT
                .fetch_update(Ordering::Relaxed, Ordering::Relaxed, |n| {
                    Some(n.checked_add(1).unwrap_or(1))
                })
                .unwrap();
            if self.index(n).is_err() {
                break n;
            }
        };
        let expires = self.deadline(ms);
        let c = &mut self.clients[i];
        c.host[..host.len()].copy_from_slice(host.as_bytes());
        c.len = host.len() as u8;
        c.port = port;
        c.expires = expires;
        c.id = id;
        c.phase = Phase::Address;
        Ok(i)
    }

    fn dial(&mut self, i: usize, addr: IpAddress) -> Phase {
        loop {
            self.ephemeral = self.ephemeral.wrapping_add(1) | 0xc000;
            if !self.handles.iter().any(|&h| {
                self.sockets
                    .get::<tcp::Socket>(h)
                    .local_endpoint()
                    .is_some_and(|p| p.port == self.ephemeral)
            }) {
                break;
            }
        }
        let tcp = self.sockets.get_mut::<tcp::Socket>(self.handles[i]);
        match tcp.connect(
            self.iface.context(),
            (addr, self.clients[i].port),
            self.ephemeral,
        ) {
            Ok(()) => Phase::Handshake,
            Err(_) => Phase::Failed(INVALID),
        }
    }

    fn next_phase(&mut self, i: usize) -> Phase {
        let c = &self.clients[i];
        match c.phase {
            Phase::Address => {
                if self.iface.ipv4_addr().is_none() {
                    return Phase::Address;
                }
                // The slot holds an exact copy of a validated UTF-8 string.
                let Ok(host) = core::str::from_utf8(&c.host[..usize::from(c.len)]) else {
                    return Phase::Failed(INVALID);
                };
                if let Ok(ip) = host.parse::<Ipv4Address>() {
                    return self.dial(i, ip.into());
                }
                if !self.have_dns {
                    return Phase::Failed(RESOLVE);
                }
                let dns = self.sockets.get_mut::<dns::Socket>(self.dns);
                match dns.start_query(self.iface.context(), host, DnsQueryType::A) {
                    Ok(q) => Phase::Lookup(q),
                    Err(_) => Phase::Failed(RESOLVE),
                }
            }
            Phase::Lookup(q) => {
                let dns = self.sockets.get_mut::<dns::Socket>(self.dns);
                // smoltcp frees the query slot on both terminal outcomes.
                match dns.get_query_result(q) {
                    Ok(ips) => match ips.first() {
                        Some(&ip) => self.dial(i, ip),
                        None => Phase::Failed(RESOLVE),
                    },
                    Err(dns::GetQueryResultError::Pending) => Phase::Lookup(q),
                    Err(dns::GetQueryResultError::Failed) => Phase::Failed(RESOLVE),
                }
            }
            Phase::Handshake => match self.sockets.get::<tcp::Socket>(self.handles[i]).state() {
                tcp::State::Established | tcp::State::CloseWait => Phase::Open,
                tcp::State::Closed => Phase::Failed(CLOSED),
                _ => Phase::Handshake,
            },
            phase => phase,
        }
    }

    fn cancel_pending(&mut self, i: usize) {
        match self.clients[i].phase {
            Phase::Lookup(q) => self
                .sockets
                .get_mut::<dns::Socket>(self.dns)
                .cancel_query(q),
            Phase::Handshake => self.sockets.get_mut::<tcp::Socket>(self.handles[i]).abort(),
            _ => {}
        }
    }

    pub(super) fn advance(&mut self, now: Instant) {
        for i in 0..COUNT {
            let c = &self.clients[i];
            // A peer that never acknowledges our FIN must not keep one
            // of the four slots forever after the caller has given it up.
            if matches!(c.phase, Phase::Closing) {
                let socket = self.sockets.get_mut::<tcp::Socket>(self.handles[i]);
                if socket.is_open() && now >= c.expires {
                    socket.abort();
                }
                if !socket.is_open() {
                    self.clients[i].phase = Phase::Idle;
                }
                continue;
            }
            if matches!(c.phase, Phase::Idle | Phase::Open | Phase::Failed(_)) {
                continue;
            }
            if now >= c.expires {
                self.cancel_pending(i);
                self.clients[i].phase = Phase::Failed(TIMEOUT);
            } else {
                self.clients[i].phase = self.next_phase(i);
            }
        }
    }

    pub(super) fn release(&mut self, i: usize) {
        if matches!(self.clients[i].phase, Phase::Open) {
            self.sockets.get_mut::<tcp::Socket>(self.handles[i]).close();
            self.clients[i] = Client {
                phase: Phase::Closing,
                expires: self.deadline(30_000),
                ..Client::EMPTY
            };
        } else {
            self.cancel_pending(i);
            self.clients[i] = Client::EMPTY;
        }
    }

    pub(super) fn connect(&mut self, host: &str, port: u16, ms: u32) -> Result<i32, i32> {
        let i = self.begin(host, port, ms)?;
        loop {
            if let Err(err) = self.tick() {
                self.release(i);
                return Err(err);
            }
            match self.clients[i].phase {
                Phase::Open => return Ok(self.clients[i].id),
                Phase::Failed(err) => {
                    self.release(i);
                    return Err(err);
                }
                _ => {}
            }
        }
    }
}
