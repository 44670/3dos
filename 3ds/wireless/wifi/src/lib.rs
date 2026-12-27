// SPDX-License-Identifier: GPL-3.0-only
//! Foreground IPv4 stack with fixed storage and a shared TCP and UDP event loop.
#![cfg_attr(target_os = "none", no_std, feature(linkage))]
mod connect;
mod datagram;
mod device;
mod poll;
use connect::{Client, Phase};
use core::cell::UnsafeCell;
use core::ffi::{CStr, c_char};
use core::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use device::{Clock, Ethernet};
use smoltcp::{
    iface::{Config, Interface, SocketHandle, SocketSet, SocketStorage},
    socket::{dhcpv4, dns, tcp},
    time::{Duration, Instant},
    wire::{EthernetAddress, IpAddress, IpCidr, IpEndpoint},
};

#[cfg(target_os = "none")]
#[panic_handler]
// The SDK supplies its own handler when linked into a 3DOX file.
#[linkage = "weak"]
fn fatal(_: &core::panic::PanicInfo<'_>) -> ! {
    unsafe extern "C" {
        fn abort() -> !;
    }
    unsafe { abort() }
}

const INVALID: i32 = -1;
const OFFLINE: i32 = -2;
const TIMEOUT: i32 = -3;
const RESOLVE: i32 = -4;
const CLOSED: i32 = -5;
const BUSY: i32 = -6;
const AGAIN: i32 = -7;
const MSGSIZE: i32 = -8;
const TCP_COUNT: usize = 4;
const DNS_SLOTS: usize = TCP_COUNT + 1;
const WINDOW: usize = 8192;
const SLOTS: usize = TCP_COUNT + datagram::COUNT + 2;

struct Storage {
    slots: [SocketStorage<'static>; SLOTS],
    // Each connecting socket can hold one query. Foreground lookup has
    // its own slot, even with all four connections pending.
    queries: [Option<dns::DnsQuery>; DNS_SLOTS],
    udp: [datagram::Metadata; datagram::COUNT],
}

// Keep packet storage in BSS even when socket metadata is nonzero.
struct Buffers {
    tcp: [[[u8; WINDOW]; 2]; TCP_COUNT],
    udp: [datagram::Buffers; datagram::COUNT],
}

struct Net {
    link: Ethernet,
    clock: Clock,
    iface: Interface,
    sockets: SocketSet<'static>,
    dhcp: SocketHandle,
    dns: SocketHandle,
    lookup: Option<connect::Lookup>,
    handles: [SocketHandle; TCP_COUNT],
    clients: [Client; TCP_COUNT],
    udp: [datagram::Slot; datagram::COUNT],
    ephemeral: u16,
    have_dns: bool,
}

static LOCK: AtomicBool = AtomicBool::new(false);
static NEXT: AtomicI32 = AtomicI32::new(1);
struct BuffersCell(UnsafeCell<(Buffers, [u8; device::FRAME])>);
struct State {
    network: UnsafeCell<Option<Net>>,
    storage: UnsafeCell<Storage>,
}

// access() serializes every use of these fields. Only a live Net
// owns references into storage and buffers, and none escape the API.
unsafe impl Sync for State {}
unsafe impl Sync for BuffersCell {}
static DATA: BuffersCell = BuffersCell(UnsafeCell::new((
    Buffers {
        tcp: [[[0; WINDOW]; 2]; TCP_COUNT],
        udp: [const { datagram::Buffers::EMPTY }; datagram::COUNT],
    },
    [0; device::FRAME],
)));

static STATE: State = State {
    network: UnsafeCell::new(None),
    storage: UnsafeCell::new(Storage {
        slots: [const { SocketStorage::EMPTY }; SLOTS],
        queries: [const { None }; DNS_SLOTS],
        udp: [const { datagram::Metadata::EMPTY }; datagram::COUNT],
    }),
};

// One foreground owner of the network and its borrowed buffers. A driver callback
// or another core cannot re-enter the stack while a call is in progress.
fn access(f: impl FnOnce(&mut Option<Net>) -> i32) -> i32 {
    #[cfg(target_os = "none")]
    {
        unsafe extern "C" {
            fn __d3_core0();
        }
        // Match the SDK's foreground-only checks before entering the driver.
        unsafe { __d3_core0() };
    }
    if LOCK.swap(true, Ordering::Acquire) {
        return BUSY;
    }
    let result = f(unsafe { &mut *STATE.network.get() });
    LOCK.store(false, Ordering::Release);
    result
}

fn online(f: impl FnOnce(&mut Net) -> Result<i32, i32>) -> i32 {
    access(|slot| {
        let Some(net) = slot.as_mut() else {
            return OFFLINE;
        };
        if net.link.lost() {
            return OFFLINE;
        }
        f(net).unwrap_or_else(|err| err)
    })
}

impl Net {
    fn next_id(&self) -> i32 {
        // One handle space also survives link restarts. Skip live IDs on wrap.
        loop {
            let id = NEXT
                .fetch_update(Ordering::Relaxed, Ordering::Relaxed, |n| {
                    Some(n.checked_add(1).unwrap_or(1))
                })
                .unwrap();
            if self.tcp_index(id).is_err()
                && self.udp_index(id).is_err()
                && self.lookup.as_ref().is_none_or(|lookup| lookup.id != id)
            {
                return id;
            }
        }
    }

    fn next_port(&mut self) -> u16 {
        self.ephemeral = self.ephemeral.wrapping_add(1) | 0xc000;
        self.ephemeral
    }

    fn new(
        mac: [u8; 6],
        seed: u64,
        buf: &'static mut Storage,
        data: &'static mut Buffers,
        mut clock: Clock,
        mut link: Ethernet,
    ) -> Self {
        let mut config = Config::new(EthernetAddress(mac).into());
        config.random_seed = seed;
        let iface = Interface::new(config, &mut link, clock.now());
        let mut sockets = SocketSet::new(&mut buf.slots[..]);
        let dhcp = sockets.add(dhcpv4::Socket::new());
        let dns = sockets.add(dns::Socket::new(&[], &mut buf.queries[..]));
        let mut handles = [SocketHandle::default(); TCP_COUNT];
        for (handle, [rx, tx]) in handles.iter_mut().zip(&mut data.tcp) {
            let mut tcp = tcp::Socket::new(
                tcp::SocketBuffer::new(&mut rx[..]),
                tcp::SocketBuffer::new(&mut tx[..]),
            );
            tcp.set_congestion_control(tcp::CongestionControl::Reno);
            tcp.set_nagle_enabled(false);
            *handle = sockets.add(tcp);
        }
        let udp = datagram::sockets(&mut sockets, &mut buf.udp, &mut data.udp);
        Self {
            link,
            clock,
            iface,
            sockets,
            dhcp,
            dns,
            lookup: None,
            handles,
            clients: [const { Client::EMPTY }; TCP_COUNT],
            udp,
            ephemeral: (seed as u16) | 0xc000,
            have_dns: false,
        }
    }

    fn tick(&mut self) -> Result<(), i32> {
        // One bounded pass, even if a full TCP window or continuous traffic
        // is ready. Egress stops when the device reports backpressure.
        let now = self.clock.now();
        self.iface.poll_maintenance(now);
        for _ in 0..4 {
            if !self.link.prepare() {
                break;
            }
            self.ingress(now);
        }
        if self.link.lost() {
            return Err(OFFLINE);
        }
        self.lease()?;
        let now = self.clock.now();
        self.advance(now);
        self.flush()
    }

    fn flush(&mut self) -> Result<(), i32> {
        self.iface
            .poll_egress(self.clock.now(), &mut self.link, &mut self.sockets);
        if self.link.lost() {
            return Err(OFFLINE);
        }
        Ok(())
    }

    fn lease(&mut self) -> Result<(), i32> {
        let old = self.iface.ipv4_addr();
        let (address, router, server) =
            match self.sockets.get_mut::<dhcpv4::Socket>(self.dhcp).poll() {
                None => return Ok(()),
                Some(dhcpv4::Event::Configured(c)) => {
                    (Some(c.address), c.router, c.dns_servers.first().copied())
                }
                Some(dhcpv4::Event::Deconfigured) => (None, None, None),
            };
        self.iface.update_ip_addrs(|addrs| {
            addrs.clear();
            if let Some(a) = address {
                let _ = addrs.push(IpCidr::Ipv4(a));
            }
        });
        self.iface.routes_mut().remove_default_ipv4_route();
        if let Some(r) = router {
            self.iface
                .routes_mut()
                .add_default_ipv4_route(r)
                .map_err(|_| OFFLINE)?;
        }
        self.have_dns = server.is_some();
        self.sockets
            .get_mut::<dns::Socket>(self.dns)
            .update_servers(server.map(IpAddress::Ipv4).as_slice());
        if old.is_some() && old != self.iface.ipv4_addr() {
            for i in 0..datagram::COUNT {
                self.release_udp(i);
            }
            for i in 0..TCP_COUNT {
                self.release(i);
                self.sockets.get_mut::<tcp::Socket>(self.handles[i]).abort();
            }
            return Err(OFFLINE);
        }
        Ok(())
    }

    fn deadline(&mut self, ms: u32) -> Instant {
        self.clock.now() + Duration::from_millis(u64::from(ms))
    }

    fn io(
        &mut self,
        fd: i32,
        ms: u32,
        mut op: impl FnMut(&mut tcp::Socket) -> Result<i32, i32>,
    ) -> Result<i32, i32> {
        let i = self.tcp_index(fd)?;
        let h = self.handles[i];
        self.wait_io(ms, |net| match net.clients[i].phase {
            Phase::Open => op(net.sockets.get_mut::<tcp::Socket>(h)),
            Phase::Failed(err) => Err(err),
            _ => Err(AGAIN),
        })
    }

    fn wait_io(
        &mut self,
        ms: u32,
        mut op: impl FnMut(&mut Self) -> Result<i32, i32>,
    ) -> Result<i32, i32> {
        let end = self.deadline(ms);
        loop {
            self.tick()?;
            match op(self) {
                Err(AGAIN) if ms > 0 => {
                    if self.clock.now() >= end {
                        return Err(TIMEOUT);
                    }
                }
                other => return other,
            }
        }
    }
}

/// # Safety
/// The driver supplies a six-byte unicast address, fresh secure random seed
/// and callbacks valid until wifi_net_stop. Frame callbacks consume buffers
/// during the call and never keep references to stack storage.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wifi_net_attach(
    mac: *const [u8; 6],
    seed: u64,
    millis: Option<device::Millis>,
    read: Option<device::Read>,
    write: Option<device::Write>,
    tx_ready: Option<device::Ready>,
) -> i32 {
    let (Some(millis), Some(read), Some(write)) = (millis, read, write) else {
        return INVALID;
    };
    if mac.is_null() || seed == 0 {
        return INVALID;
    }
    let bytes = unsafe { *mac };
    if bytes[0] & 1 != 0 || bytes == [0; 6] {
        return INVALID;
    }
    access(|slot| {
        if slot.is_some() {
            return BUSY;
        }
        // The previous session released all socket borrows in wifi_net_stop.
        let buf = unsafe { &mut *STATE.storage.get() };
        let (data, frame) = unsafe { &mut *DATA.0.get() };
        *slot = Some(Net::new(
            bytes,
            seed,
            buf,
            data,
            Clock::new(millis),
            Ethernet::new(read, write, tx_ready, frame),
        ));
        0
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn wifi_net_status() -> i32 {
    access(|slot| match slot {
        None => OFFLINE,
        Some(net) if net.link.lost() => CLOSED,
        Some(net) => net.iface.ipv4_addr().is_some() as i32,
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn wifi_net_stop() {
    access(|slot| {
        *slot = None;
        // Destroy the sockets before clearing the memory they borrowed.
        let storage = unsafe { &mut *STATE.storage.get() };
        storage.slots.fill_with(|| SocketStorage::EMPTY);
        storage.queries.fill_with(|| None);
        storage.udp.fill_with(|| datagram::Metadata::EMPTY);
        let (data, frame) = unsafe { &mut *DATA.0.get() };
        for buffer in data.tcp.iter_mut().flatten() {
            buffer.fill(0);
        }
        data.udp.fill_with(|| datagram::Buffers::EMPTY);
        frame.fill(0);
        0
    });
}

unsafe fn with_host(
    host: *const c_char,
    f: impl FnOnce(&mut Net, &str) -> Result<i32, i32>,
) -> i32 {
    if host.is_null() {
        return INVALID;
    }
    let Ok(name) = unsafe { CStr::from_ptr(host) }.to_str() else {
        return INVALID;
    };
    online(|net| f(net, name))
}

/// # Safety
/// The host is a readable NUL-terminated string. The caller provides exclusive
/// access to capacity aligned u32 outputs, disjoint from the host string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_dns_resolve_ipv4(
    host: *const c_char,
    addresses: *mut u32,
    capacity: usize,
    ms: u32,
) -> i32 {
    if addresses.is_null() || !addresses.is_aligned() || capacity == 0 || ms == 0 {
        return INVALID;
    }
    unsafe {
        with_host(host, |net, name| {
            // Stage the response so even an uninitialised C buffer is valid.
            let mut result = [0u32; 8];
            let len = capacity.min(result.len());
            let count = net.resolve(name, &mut result[..len], ms)?;
            core::ptr::copy_nonoverlapping(result.as_ptr(), addresses, count);
            Ok(count as i32)
        })
    }
}

/// # Safety
/// The name must be readable through the terminating NUL during this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_dns_start_ipv4(host: *const c_char, ms: u32) -> i32 {
    unsafe { with_host(host, |net, name| net.start_lookup(name, ms)) }
}

/// # Safety
/// The caller supplies exclusive access to capacity writable u32 entries.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_dns_poll_ipv4(id: i32, addresses: *mut u32, capacity: usize) -> i32 {
    if addresses.is_null() || !addresses.is_aligned() || capacity == 0 {
        return INVALID;
    }
    online(|net| {
        let mut result = [0u32; 8];
        let len = capacity.min(result.len());
        let count = net.poll_lookup(id, &mut result[..len])?;
        unsafe { core::ptr::copy_nonoverlapping(result.as_ptr(), addresses, count) };
        Ok(count as i32)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn d3_dns_cancel(id: i32) -> i32 {
    access(|slot| {
        slot.as_mut()
            .ok_or(OFFLINE)
            .and_then(|net| net.cancel_lookup(id))
            .unwrap_or_else(|err| err)
    })
}

/// # Safety
/// The host must be a NUL-terminated string readable during this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_tcp_connect(host: *const c_char, port: u16, ms: u32) -> i32 {
    unsafe { with_host(host, |net, name| net.connect(name, port, ms)) }
}

/// # Safety
/// The host must be a NUL-terminated string readable during this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_tcp_connect_async(host: *const c_char, port: u16) -> i32 {
    unsafe {
        with_host(host, |net, name| {
            let i = net.begin(name, port, 30_000)?;
            Ok(net.clients[i].id)
        })
    }
}

unsafe fn local_endpoint(
    address: *mut u32,
    port: *mut u16,
    get: impl FnOnce(&Net) -> Result<IpEndpoint, i32>,
) -> i32 {
    if address.is_null() || port.is_null() || !address.is_aligned() || !port.is_aligned() {
        return INVALID;
    }
    online(|net| {
        let local = get(net)?;
        let IpAddress::Ipv4(ip) = local.addr;
        unsafe {
            address.write(u32::from_ne_bytes(ip.octets()));
            port.write(local.port.to_be());
        }
        Ok(0)
    })
}

/// # Safety
/// The caller provides two disjoint, aligned, writable output fields.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_tcp_getsockname(fd: i32, address: *mut u32, port: *mut u16) -> i32 {
    unsafe {
        local_endpoint(address, port, |net| {
            let i = net.tcp_index(fd)?;
            match net.clients[i].phase {
                Phase::Address | Phase::Lookup(_) => return Err(AGAIN),
                Phase::Failed(err) => return Err(err),
                Phase::Handshake | Phase::Open => {}
                _ => return Err(INVALID),
            }
            // The socket owns its source address and port from the first SYN.
            // A DHCP address alone cannot identify a particular connection.
            net.sockets
                .get::<tcp::Socket>(net.handles[i])
                .local_endpoint()
                .ok_or(CLOSED)
        })
    }
}

/// # Safety
/// The caller owns a readable range of len bytes until the call returns.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_tcp_send(fd: i32, src: *const u8, len: usize, ms: u32) -> i32 {
    if len > i32::MAX as usize || (src.is_null() && len > 0) {
        return INVALID;
    }
    online(|net| {
        let count = net.io(fd, ms, |tcp| {
            if len == 0 {
                return Ok(0);
            }
            let bytes = unsafe { core::slice::from_raw_parts(src, len) };
            match tcp.send_slice(bytes) {
                Ok(0) => Err(AGAIN),
                Ok(n) => Ok(n as i32),
                Err(_) => Err(CLOSED),
            }
        })?;
        if count > 0 {
            net.flush()?;
        }
        Ok(count)
    })
}

/// # Safety
/// The caller exclusively owns a writable range of len bytes until return.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_tcp_recv(fd: i32, dst: *mut u8, len: usize, ms: u32) -> i32 {
    if len > i32::MAX as usize || (dst.is_null() && len > 0) {
        return INVALID;
    }
    online(|net| {
        net.io(fd, ms, |tcp| {
            if len == 0 {
                return Ok(0);
            }
            let buf = unsafe { core::slice::from_raw_parts_mut(dst, len) };
            match tcp.recv_slice(buf) {
                Ok(0) => Err(AGAIN),
                Ok(n) => Ok(n as i32),
                Err(tcp::RecvError::Finished) => Ok(0),
                Err(_) => Err(CLOSED),
            }
        })
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn d3_tcp_close(fd: i32) -> i32 {
    online(|net| {
        let i = net.tcp_index(fd)?;
        net.release(i);
        net.flush()?;
        Ok(0)
    })
}
