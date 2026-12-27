// SPDX-License-Identifier: GPL-3.0-only
//! Read the MCU's calendar without changing the console clock.

fn decode([sec, min, hour, _, day, month, year]: [u8; 7]) -> Option<u32> {
    fn bcd(v: u8, max: u32) -> Option<u32> {
        let value = u32::from(v >> 4) * 10 + u32::from(v & 15);
        (v >> 4 <= 9 && v & 15 <= 9 && value <= max).then_some(value)
    }

    let year = bcd(year, 99)?;
    let month = bcd(month, 12)?.checked_sub(1)? as usize;
    let day = bcd(day, 31)?.checked_sub(1)?;
    let mut lengths = [31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31];
    // The RTC calendar covers 2000 through 2099, including leap year 2000.
    if year.is_multiple_of(4) {
        lengths[1] = 29;
    }
    if day >= lengths[month] {
        return None;
    }
    let days = year * 365 + year.div_ceil(4) + lengths[..month].iter().sum::<u32>() + day;
    Some(days * 86400 + bcd(hour, 23)? * 3600 + bcd(min, 59)? * 60 + bcd(sec, 59)?)
}

/// Seconds since 2000-01-01 on the raw MCU calendar. No time zone is implied.
#[cfg(target_arch = "arm")]
pub fn seconds() -> Option<u32> {
    use crate::i2c::{Key, read};
    crate::hw::core0();
    let sample = || decode(read(Key::CLOCK, 0x30)?);
    let mut previous = sample()?;
    // Discard a torn read if the counter rolled during the I2C transfer.
    for _ in 0..2 {
        let current = sample()?;
        if current == previous || current == previous + 1 {
            return Some(current);
        }
        previous = current;
    }
    None
}

#[cfg(target_arch = "arm")]
#[unsafe(no_mangle)]
extern "C" fn d3_3ds_rtc_seconds() -> u32 {
    seconds().unwrap_or(u32::MAX)
}

#[cfg(test)]
mod tests {
    use super::decode;

    #[test]
    fn calendar_edges() {
        assert_eq!(decode([0, 0, 0, 0xff, 1, 1, 0]), Some(0));
        assert_eq!(decode([0, 0, 0, 0, 1, 3, 0]), Some(60 * 86400));
        assert_eq!(decode([0, 0, 0, 0, 1, 1, 1]), Some(366 * 86400));
        assert_eq!(decode([0, 0, 0, 0, 0x29, 2, 0x23]), None);
        assert_eq!(decode([0, 0, 0, 0, 0x31, 4, 0x24]), None);
        assert_eq!(decode([0x1a, 0, 0, 0, 1, 1, 0]), None);
        assert_eq!(decode([0, 0x60, 0, 0, 1, 1, 0]), None);
        assert_eq!(decode([0, 0, 0x24, 0, 1, 1, 0]), None);
        assert_eq!(decode([0, 0, 0, 0, 0, 0, 0]), None);
        assert_eq!(
            decode([0x59, 0x59, 0x23, 0, 0x31, 0x12, 0x99]),
            Some(36525 * 86400 - 1)
        );
    }
}
