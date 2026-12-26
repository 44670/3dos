// SPDX-License-Identifier: GPL-3.0-only
use smoltcp::phy::{Device, DeviceCapabilities, Medium, PacketMeta, RxToken, TxToken};
use smoltcp::time::Instant;
use smoltcp::wire::{Ipv4Address, Ipv4Packet, UdpPacket};

pub(super) const IP_MTU: usize = 1500;
pub(super) const FRAME: usize = 14 + IP_MTU;
pub type Millis = extern "C" fn() -> u32;
pub type Read = unsafe extern "C" fn(*mut u8, usize) -> i32;
pub type Write = unsafe extern "C" fn(*const u8, usize) -> i32;
pub type Ready = extern "C" fn() -> i32;

pub struct Clock {
    millis: Millis,
    last: u32,
    elapsed: i64,
}

impl Clock {
    pub fn new(millis: Millis) -> Self {
        Self {
            millis,
            last: millis(),
            elapsed: 0,
        }
    }

    pub fn now(&mut self) -> Instant {
        let time = (self.millis)();
        self.elapsed += i64::from(time.wrapping_sub(self.last));
        self.last = time;
        Instant::from_millis(self.elapsed)
    }
}

// smoltcp chooses DNS client ports independently of bound UDP sockets.
// Track resolver traffic separately from application sends to the same
// server. The stack still validates the frame, checksum and DNS question.
#[derive(Clone, Copy, PartialEq, Eq)]
struct Query {
    server: Ipv4Address,
    port: u16,
    id: u16,
}

impl Query {
    fn parse(frame: &[u8], reply: bool) -> Option<Self> {
        if frame.len() < 54 || frame[12..14] != [8, 0] || frame[23] != 17 {
            return None;
        }
        let ip = Ipv4Packet::new_checked(&frame[14..]).ok()?;
        if ip.version() != 4 || ip.more_frags() || ip.frag_offset() != 0 {
            return None;
        }
        let udp = UdpPacket::new_checked(ip.payload()).ok()?;
        let (server, port, service) = if reply {
            (ip.src_addr(), udp.dst_port(), udp.src_port())
        } else {
            (ip.dst_addr(), udp.src_port(), udp.dst_port())
        };
        let payload = udp.payload();
        if service != 53 || payload.len() < 12 || (payload[2] & 0x80 != 0) != reply {
            return None;
        }
        Some(Self {
            server,
            port,
            id: u16::from_be_bytes([payload[0], payload[1]]),
        })
    }
}

pub struct Ethernet {
    read: Read,
    tx_ready: Option<Ready>,
    rx: &'static mut [u8; FRAME],
    len: usize,
    output: Output,
}

struct Output {
    write: Write,
    lost: bool,
    queries: [Option<Query>; super::DNS_SLOTS],
}

impl Ethernet {
    pub fn new(
        read: Read,
        write: Write,
        tx_ready: Option<Ready>,
        rx: &'static mut [u8; FRAME],
    ) -> Self {
        Self {
            read,
            tx_ready,
            rx,
            len: 0,
            output: Output {
                write,
                lost: false,
                queries: [None; super::DNS_SLOTS],
            },
        }
    }

    pub fn lost(&self) -> bool {
        self.output.lost
    }

    // smoltcp hands out a reply token with every receive token. Leave
    // inbound frames on the device until it can accept that reply.
    fn ready(&mut self) -> bool {
        if self.lost() {
            return false;
        }
        let available = self.tx_ready.map_or(1, |check| check());
        self.output.lost = available < 0;
        available > 0
    }

    // One driver read. Dispatch borrows exactly these bytes until the
    // receive token is consumed, with no extra frame on the ARM stack.
    pub fn prepare(&mut self) -> bool {
        if !self.ready() {
            return false;
        }
        let n = unsafe { (self.read)(self.rx.as_mut_ptr(), FRAME) };
        if n == 0 {
            return false;
        }
        if !(14..=FRAME as i32).contains(&n) {
            self.output.lost = true;
            return false;
        }
        self.len = n as usize;
        true
    }

    pub fn resolver_reply(&mut self) -> Option<u16> {
        let q = Query::parse(&self.rx[..self.len], true)?;
        let keys = &mut self.output.queries;
        let index = keys.iter().position(|&key| key == Some(q))?;
        keys.copy_within(index + 1.., index);
        keys[keys.len() - 1] = None;
        Some(q.port)
    }
}

pub struct Rx<'a>(&'a [u8]);
pub struct Tx<'a> {
    output: &'a mut Output,
    application: bool,
}

impl RxToken for Rx<'_> {
    fn consume<R, F: FnOnce(&[u8]) -> R>(self, f: F) -> R {
        f(self.0)
    }
}

impl Output {
    fn token(&mut self) -> Tx<'_> {
        Tx {
            output: self,
            application: false,
        }
    }

    fn remember(&mut self, q: Query) {
        // Retransmission refreshes a key. Cancelled lookups age out as new
        // ones are transmitted. Keep one entry per possible active query.
        let keys = &mut self.queries;
        let end = keys
            .iter()
            .position(|key| *key == Some(q))
            .unwrap_or(keys.len() - 1);
        keys[..=end].rotate_right(1);
        keys[0] = Some(q);
    }
}

impl TxToken for Tx<'_> {
    fn set_meta(&mut self, meta: PacketMeta) {
        self.application = meta.id != 0;
    }

    fn consume<R, F: FnOnce(&mut [u8]) -> R>(self, len: usize, f: F) -> R {
        let mut frame = [0; FRAME];
        let result = f(&mut frame[..len]);
        if !self.application
            && let Some(q) = Query::parse(&frame[..len], false)
        {
            self.output.remember(q);
        }
        if unsafe { (self.output.write)(frame.as_ptr(), len) } != len as i32 {
            self.output.lost = true;
        }
        result
    }
}

impl Device for Ethernet {
    type RxToken<'a> = Rx<'a>;
    type TxToken<'a> = Tx<'a>;

    fn capabilities(&self) -> DeviceCapabilities {
        let mut caps = DeviceCapabilities::default();
        caps.medium = Medium::Ethernet;
        caps.max_transmission_unit = FRAME;
        caps.max_burst_size = Some(4);
        caps
    }

    fn receive(&mut self, _: Instant) -> Option<(Rx<'_>, Tx<'_>)> {
        let len = core::mem::take(&mut self.len);
        if len == 0 {
            return None;
        }
        Some((Rx(&self.rx[..len]), self.output.token()))
    }

    fn transmit(&mut self, _: Instant) -> Option<Tx<'_>> {
        self.ready().then(|| self.output.token())
    }
}
