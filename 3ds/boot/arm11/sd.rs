// SPDX-License-Identifier: GPL-3.0-only
//! Read and verify the first menu with a bounded, read-only SD session.
use crate::{
    image::{BLOCK, HEADER_SIZE, Header, crc32},
    mail, tmio,
};

pub fn menu(ram: &mut crate::image::Storage) -> Result<Header, u32> {
    if mail::read(mail::SD_CONFIG) & 0x301 != 0x100 {
        return Err(0x20);
    }
    tmio::with_volume(|volume| {
        volume.open(c"/3dos/menu.3dox", |file, len| {
            let mut sector = [0; BLOCK];
            file.read_exact(&mut sector, 0x30)?;
            let header = Header::parse(&sector)?;
            if len != HEADER_SIZE + header.size {
                return Err(0x32);
            }
            file.seek_payload()?;
            let dest = &mut ram.slot(&header)[..header.size as usize];
            file.read_exact(dest, 0x33)?;
            if crc32(0, dest) != header.crc {
                return Err(0x34);
            }
            Ok(header)
        })
    })
    .map_err(|(code, status)| {
        mail::write(16, status);
        code
    })
}
