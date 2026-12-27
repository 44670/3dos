// SPDX-License-Identifier: GPL-3.0-only
// A slot owns its DNS query until completion, cancellation or timeout.
// The blocking and polled APIs both advance these slots from Net::tick.
use super::{BUSY, CLOSED, INVALID, Net, RESOLVE, TCP_COUNT, TIMEOUT};
use smoltcp::{
    socket::{dns, tcp},
    time::{Duration, Instant},
    wire::{DnsQueryType, IpAddress, Ipv4Address},
};

const CLOSE_TIMEOUT: Duration = Duration::from_secs(30);
const FINAL_ACK_GRACE: Duration = Duration::from_secs(3);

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

// One standalone lookup shares the existing DNS socket with connecting TCP
// clients. No pointer into the caller's address buffer survives a poll.
pub(super) struct Lookup {
    pub id: i32,
    host: [u8; 253],
    len: u8,
    literal: Option<u32>,
    query: Option<dns::QueryHandle>,
    expires: Instant,
}

impl Net {
    pub(super) fn start_lookup(&mut self, host: &str, ms: u32) -> Result<i32, i32> {
        let name = host.strip_suffix('.').unwrap_or(host);
        if ms == 0
            || name.len() > 253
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
        if self.lookup.is_some() {
            return Err(BUSY);
        }

        let id = self.next_id();
        let mut lookup = Lookup {
            id,
            host: [0; 253],
            len: name.len() as u8,
            literal: host
                .parse::<Ipv4Address>()
                .ok()
                .map(|ip| u32::from_ne_bytes(ip.octets())),
            query: None,
            expires: self.deadline(ms),
        };
        lookup.host[..name.len()].copy_from_slice(name.as_bytes());
        self.lookup = Some(lookup);
        Ok(id)
    }

    pub(super) fn cancel_lookup(&mut self, id: i32) -> Result<i32, i32> {
        let lookup = self.lookup.take_if(|l| l.id == id).ok_or(INVALID)?;
        if let Some(query) = lookup.query {
            self.sockets
                .get_mut::<dns::Socket>(self.dns)
                .cancel_query(query);
        }
        Ok(0)
    }

    pub(super) fn poll_lookup(&mut self, id: i32, out: &mut [u32]) -> Result<usize, i32> {
        let lookup = self.lookup.as_ref().filter(|l| l.id == id).ok_or(INVALID)?;
        if let Some(ip) = lookup.literal {
            self.lookup = None;
            out[0] = ip;
            return Ok(1);
        }
        let expires = lookup.expires;
        let result = self.tick();
        if result.is_err() || self.clock.now() >= expires {
            self.cancel_lookup(id)?;
            return Err(result.err().unwrap_or(TIMEOUT));
        }
        let lookup = self.lookup.as_mut().ok_or(INVALID)?;
        let dns = self.sockets.get_mut::<dns::Socket>(self.dns);
        let Some(query) = lookup.query else {
            if self.iface.ipv4_addr().is_none() {
                return Err(super::AGAIN);
            }
            if !self.have_dns {
                self.lookup = None;
                return Err(RESOLVE);
            }
            let name = core::str::from_utf8(&lookup.host[..lookup.len as usize]).unwrap();
            return match dns.start_query(self.iface.context(), name, DnsQueryType::A) {
                Ok(query) => {
                    lookup.query = Some(query);
                    Err(super::AGAIN)
                }
                Err(error) => {
                    self.lookup = None;
                    Err(match error {
                        dns::StartQueryError::NoFreeSlot => BUSY,
                        _ => INVALID,
                    })
                }
            };
        };
        // Both terminal results consume the socket's query handle.
        let result = dns.get_query_result(query);
        if matches!(result, Err(dns::GetQueryResultError::Pending)) {
            return Err(super::AGAIN);
        }
        self.lookup = None;
        let ips = result.map_err(|_| RESOLVE)?;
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
        if count == 0 { Err(RESOLVE) } else { Ok(count) }
    }

    pub(super) fn resolve(&mut self, host: &str, out: &mut [u32], ms: u32) -> Result<usize, i32> {
        let id = self.start_lookup(host, ms)?;
        loop {
            match self.poll_lookup(id, out) {
                Err(super::AGAIN) => continue,
                result => return result,
            }
        }
    }

    pub(super) fn tcp_index(&self, fd: i32) -> Result<usize, i32> {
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
        let i = self.connection_slot().ok_or(BUSY)?;
        let id = self.next_id();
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

    fn connection_slot(&mut self) -> Option<usize> {
        let mut closing = None;
        let mut drained = None;
        let now = self.clock.now();
        for (i, client) in self.clients.iter().enumerate() {
            if client.id != 0 {
                continue;
            }
            let socket = self.sockets.get::<tcp::Socket>(self.handles[i]);
            if !socket.is_open() {
                return Some(i);
            }
            if !matches!(client.phase, Phase::Closing) {
                continue;
            }
            // Prefer a fully acknowledged close. If the final FIN or its
            // ACK is lost, allow retries before reusing a drained socket.
            // Unacknowledged application bytes keep the full close timeout.
            if socket.state() == tcp::State::FinWait2 {
                closing = Some(i);
            } else if socket.send_queue() == 0
                && now >= client.expires - CLOSE_TIMEOUT + FINAL_ACK_GRACE
            {
                drained = Some(i);
            }
        }
        let i = closing.or(drained)?;
        self.sockets.get_mut::<tcp::Socket>(self.handles[i]).abort();
        Some(i)
    }

    fn dial(&mut self, i: usize, addr: IpAddress) -> Phase {
        let local_port = loop {
            let port = self.next_port();
            if !self.handles.iter().any(|&h| {
                self.sockets
                    .get::<tcp::Socket>(h)
                    .local_endpoint()
                    .is_some_and(|p| p.port == port)
            }) {
                break port;
            }
        };
        let tcp = self.sockets.get_mut::<tcp::Socket>(self.handles[i]);
        match tcp.connect(
            self.iface.context(),
            (addr, self.clients[i].port),
            local_port,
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
        for i in 0..TCP_COUNT {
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
                expires: self.clock.now() + CLOSE_TIMEOUT,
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
