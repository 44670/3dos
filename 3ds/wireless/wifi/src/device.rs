// SPDX-License-Identifier: GPL-3.0-only
use smoltcp::phy::{Device, DeviceCapabilities, Medium, RxToken, TxToken};
use smoltcp::time::Instant;

const FRAME: usize = 1514;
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

pub struct Ethernet {
    read: Read,
    write: Write,
    tx_ready: Option<Ready>,
    pub lost: bool,
}

impl Ethernet {
    pub fn new(read: Read, write: Write, tx_ready: Option<Ready>) -> Self {
        Self {
            read,
            write,
            tx_ready,
            lost: false,
        }
    }

    // smoltcp hands out a reply token with every receive token. Leave
    // inbound frames on the device until it can accept that reply.
    fn ready(&mut self) -> bool {
        if self.lost {
            return false;
        }
        let available = self.tx_ready.map_or(1, |check| check());
        self.lost = available < 0;
        available > 0
    }
}

pub struct Rx([u8; FRAME], usize);
pub struct Tx<'a>(&'a mut Ethernet);

impl RxToken for Rx {
    fn consume<R, F: FnOnce(&[u8]) -> R>(self, f: F) -> R {
        f(&self.0[..self.1])
    }
}

impl TxToken for Tx<'_> {
    fn consume<R, F: FnOnce(&mut [u8]) -> R>(self, len: usize, f: F) -> R {
        let mut frame = [0; FRAME];
        let result = f(&mut frame[..len]);
        if unsafe { (self.0.write)(frame.as_ptr(), len) } != len as i32 {
            self.0.lost = true;
        }
        result
    }
}

impl Device for Ethernet {
    type RxToken<'a> = Rx;
    type TxToken<'a> = Tx<'a>;

    fn capabilities(&self) -> DeviceCapabilities {
        let mut caps = DeviceCapabilities::default();
        caps.medium = Medium::Ethernet;
        caps.max_transmission_unit = FRAME;
        caps.max_burst_size = Some(4);
        caps
    }

    fn receive(&mut self, _: Instant) -> Option<(Rx, Tx<'_>)> {
        if !self.ready() {
            return None;
        }
        let mut rx = Rx([0; FRAME], 0);
        let n = unsafe { (self.read)(rx.0.as_mut_ptr(), FRAME) };
        if n == 0 {
            return None;
        }
        if !(14..=FRAME as i32).contains(&n) {
            self.lost = true;
            return None;
        }
        rx.1 = n as usize;
        Some((rx, Tx(self)))
    }

    fn transmit(&mut self, _: Instant) -> Option<Tx<'_>> {
        self.ready().then_some(Tx(self))
    }
}
