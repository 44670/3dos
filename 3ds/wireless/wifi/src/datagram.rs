// SPDX-License-Identifier: GPL-3.0-only
//! Unfragmented IPv4 datagrams on the same interface as TCP, DHCP and DNS.
use super::{AGAIN, BUSY, INVALID, MSGSIZE, Net, device::IP_MTU, local_endpoint, online};
use smoltcp::{
    iface::{SocketHandle, SocketSet},
    socket::{Socket, udp},
    wire::{IpAddress, IpEndpoint, Ipv4Address},
};

pub(super) const COUNT: usize = 4;
const MAX: usize = IP_MTU - 20 - 8;
const RX: usize = 4;

pub(super) struct Metadata {
    rx: [udp::PacketMetadata; RX],
    tx: [udp::PacketMetadata; 1],
}

impl Metadata {
    pub const EMPTY: Self = Self {
        rx: [udp::PacketMetadata::EMPTY; RX],
        tx: [udp::PacketMetadata::EMPTY; 1],
    };
}

pub(super) struct Buffers {
    rx: [u8; RX * MAX],
    tx: [u8; MAX],
}

impl Buffers {
    pub const EMPTY: Self = Self {
        rx: [0; RX * MAX],
        tx: [0; MAX],
    };
}

#[derive(Default, Clone, Copy)]
pub(super) struct Slot {
    id: i32,
    handle: SocketHandle,
}

pub(super) fn sockets(
    set: &mut SocketSet<'static>,
    metadata: &'static mut [Metadata; COUNT],
    buffers: &'static mut [Buffers; COUNT],
) -> [Slot; COUNT] {
    let mut slots = [Slot::default(); COUNT];
    for ((slot, meta), bytes) in slots.iter_mut().zip(metadata).zip(buffers) {
        // With a single TX slot, can_send means even a maximum-size packet fits.
        slot.handle = set.add(udp::Socket::new(
            udp::PacketBuffer::new(&mut meta.rx[..], &mut bytes.rx[..]),
            udp::PacketBuffer::new(&mut meta.tx[..], &mut bytes.tx[..]),
        ));
    }
    slots
}

impl Net {
    pub(super) fn udp_index(&self, fd: i32) -> Result<usize, i32> {
        self.udp
            .iter()
            .position(|s| fd > 0 && s.id == fd)
            .ok_or(INVALID)
    }

    pub(super) fn datagram(&self, i: usize) -> &udp::Socket<'static> {
        self.sockets.get::<udp::Socket>(self.udp[i].handle)
    }

    fn port_busy(&self, port: u16) -> bool {
        // DHCP owns its client port even before the first lease.
        port == 68 || (0..COUNT).any(|i| self.datagram(i).endpoint().port == port)
    }

    pub(super) fn release_udp(&mut self, i: usize) {
        self.sockets
            .get_mut::<udp::Socket>(self.udp[i].handle)
            .close();
        self.udp[i].id = 0;
    }

    pub(super) fn ingress(&mut self, now: smoltcp::time::Instant) {
        // smoltcp checks UDP listeners before DNS. Temporarily omit only
        // a matching listener for this one resolver reply. Its queues
        // survive, and no socket can be opened while the stack is busy.
        let paused = self.link.resolver_reply().and_then(|port| {
            let i = (0..COUNT).find(|&i| self.datagram(i).endpoint().port == port)?;
            let Socket::Udp(socket) = self.sockets.remove(self.udp[i].handle) else {
                unreachable!()
            };
            Some((i, socket))
        });
        self.iface
            .poll_ingress_single(now, &mut self.link, &mut self.sockets);
        if let Some((i, socket)) = paused {
            self.udp[i].handle = self.sockets.add(socket);
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn d3_udp_open(mut port: u16) -> i32 {
    online(|net| {
        let i = net.udp.iter().position(|s| s.id == 0).ok_or(BUSY)?;
        if port == 0 {
            loop {
                port = net.next_port();
                if !net.port_busy(port) {
                    break;
                }
            }
        } else if net.port_busy(port) {
            return Err(BUSY);
        }
        net.sockets
            .get_mut::<udp::Socket>(net.udp[i].handle)
            .bind(port)
            .map_err(|_| INVALID)?;
        let id = net.next_id();
        net.udp[i].id = id;
        Ok(id)
    })
}

/// # Safety
/// The caller provides two disjoint, aligned, writable output fields.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_udp_getsockname(fd: i32, address: *mut u32, port: *mut u16) -> i32 {
    unsafe {
        local_endpoint(address, port, |net| {
            let i = net.udp_index(fd)?;
            let ip = net.iface.ipv4_addr().ok_or(AGAIN)?;
            Ok(IpEndpoint::new(ip.into(), net.datagram(i).endpoint().port))
        })
    }
}

/// # Safety
/// A nonempty payload is readable for the duration of the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_udp_sendto(
    fd: i32,
    src: *const u8,
    len: usize,
    address: u32,
    port: u16,
    ms: u32,
) -> i32 {
    if len > MAX {
        return MSGSIZE;
    }
    let ip = Ipv4Address::from(address.to_ne_bytes());
    if (len != 0 && src.is_null()) || port == 0 || ip.is_unspecified() || ip.is_multicast() {
        return INVALID;
    }
    online(|net| {
        let h = net.udp[net.udp_index(fd)?].handle;
        let bytes = if len == 0 {
            &[]
        } else {
            unsafe { core::slice::from_raw_parts(src, len) }
        };
        net.wait_io(ms, |net| {
            if net.iface.ipv4_addr().is_none() {
                return Err(AGAIN);
            }
            let socket = net.sockets.get_mut::<udp::Socket>(h);
            let mut dst = udp::UdpMetadata::from((ip, port));
            dst.meta.id = 1;
            socket.send_slice(bytes, dst).map_err(|e| match e {
                udp::SendError::BufferFull => AGAIN,
                udp::SendError::Unaddressable => INVALID,
            })?;
            net.flush()?;
            Ok(len as i32)
        })
    })
}

/// # Safety
/// The destination and any source fields are writable, aligned and disjoint.
/// A zero capacity permits a null destination. Both source fields are optional.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn d3_udp_recvfrom(
    fd: i32,
    dst: *mut u8,
    capacity: usize,
    address: *mut u32,
    port: *mut u16,
    ms: u32,
) -> i32 {
    if (capacity > 0 && dst.is_null()) || !address.is_aligned() || !port.is_aligned() {
        return INVALID;
    }
    online(|net| {
        let i = net.udp_index(fd)?;
        let h = net.udp[i].handle;
        let receive = |net: &mut Net| {
            let socket = net.sockets.get_mut::<udp::Socket>(h);
            let (bytes, meta) = socket.recv().map_err(|_| AGAIN)?;
            if bytes.len() > capacity {
                return Err(MSGSIZE);
            }
            let IpAddress::Ipv4(ip) = meta.endpoint.addr;
            unsafe {
                if !bytes.is_empty() {
                    core::ptr::copy_nonoverlapping(bytes.as_ptr(), dst, bytes.len());
                }
                if !address.is_null() {
                    address.write(u32::from_ne_bytes(ip.octets()));
                }
                if !port.is_null() {
                    port.write(meta.endpoint.port);
                }
            }
            Ok(bytes.len() as i32)
        };
        // Poll may already have filled this queue. Make room before taking
        // another batch from the device, even on a nonblocking receive.
        if net.datagram(i).can_recv() {
            receive(net)
        } else {
            net.wait_io(ms, receive)
        }
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn d3_udp_close(fd: i32) -> i32 {
    online(|net| {
        let i = net.udp_index(fd)?;
        net.release_udp(i);
        Ok(0)
    })
}
