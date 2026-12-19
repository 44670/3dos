// SPDX-License-Identifier: GPL-3.0-only
//! Read a public file on the console SD without an allocator or C stdio.
#![no_std]

use three_dos::{
    debug_log,
    fs::{Error, File, SeekFrom},
};

fn inspect() -> Result<(), Error> {
    let mut file = File::open("/boot.firm")?;
    let mut magic = [0; 4];
    file.read_exact(&mut magic)?;
    debug_log(format_args!(
        "boot.firm, {} bytes, magic {magic:02x?}\n",
        file.len()
    ));

    let end = file.seek(SeekFrom::End(0))?;
    assert_eq!(end, file.len());
    assert_eq!(file.read(&mut magic)?, 0);
    file.seek(SeekFrom::Start(0))?;
    let mut again = [0; 4];
    file.read_exact(&mut again)?;
    assert_eq!(file.position()?, 4);
    assert_eq!(magic, again);
    file.close()
}

#[unsafe(no_mangle)]
pub extern "C" fn main() -> i32 {
    match inspect() {
        Ok(()) => {
            debug_log(format_args!("Read complete\n"));
            0
        }
        Err(error) => {
            debug_log(format_args!("SD read failed: {error:?}\n"));
            1
        }
    }
}
