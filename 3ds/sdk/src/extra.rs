// SPDX-License-Identifier: GPL-3.0-only
//! New 3DS C-stick and digital triggers. The device streams seven useful
//! bytes on I2C3. See GBATEK, "New3DS C-Stick and ZL/ZR-Buttons".
use crate::sticks::Sticks;
use three_dos_core::{Gamepad, capability};

#[derive(Default, Copy, Clone, Debug, PartialEq)]
struct Report {
    x: i16,
    y: i16,
    zl: bool,
    zr: bool,
}

impl Report {
    fn decode([status, buttons, _, _, marker, a, b]: [u8; 7]) -> Option<Self> {
        if status & 0xfc != 0x80 || marker != 0xff {
            return None;
        }
        // Keep the full diagonal projection for calibration, including -256.
        let a = i16::from(a as i8);
        let b = i16::from(b as i8);
        Some(Self {
            x: a - b,
            y: a + b,
            zl: buttons & 4 != 0,
            zr: buttons & 2 != 0,
        })
    }

    fn apply(self, pad: &mut Gamepad, sticks: &mut Sticks) {
        pad.capabilities |= capability::RIGHT_STICK | capability::TRIGGERS;
        let xy = [self.x, self.y];
        sticks.raw[1] = Some(xy);
        [pad.rx, pad.ry] = sticks.axes[1].map(xy);
        pad.lt = if self.zl { u16::MAX } else { 0 };
        pad.rt = if self.zr { u16::MAX } else { 0 };
    }
}

#[cfg(target_arch = "arm")]
pub struct Extra {
    last: Option<Report>,
    at: u32,
}

#[cfg(target_arch = "arm")]
impl Extra {
    // A USB pause or reload must not leave a transaction half finished.
    fn read() -> Option<Report> {
        crate::hw::without_irq(crate::i2c::read_exthid).and_then(Report::decode)
    }

    pub fn probe() -> Option<Self> {
        if !crate::hw::is_lgr2() {
            return None;
        }
        let report = Self::read()?;
        Some(Self {
            last: Some(report),
            at: crate::hw::now(),
        })
    }

    pub fn refresh(&mut self, now: u32) {
        // GPIO3.0 goes low on a change and returns high after the read.
        // Recover missed releases and back off on a missing device.
        let age = now.wrapping_sub(self.at);
        let due = match self.last {
            None => age >= 250_000,
            Some(value) => {
                let refresh = if value == Report::default() {
                    250_000
                } else {
                    32_000
                };
                age >= refresh || (age >= 4_000 && crate::hw::read16(0x1014_7020) & 1 == 0)
            }
        };
        if due {
            self.last = Self::read();
            self.at = now;
        }
    }

    pub fn apply(&self, pad: &mut Gamepad, sticks: &mut Sticks) {
        sticks.raw[1] = None;
        if let Some(report) = self.last {
            report.apply(pad, sticks);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn projection_preserves_small_and_unequal_signals() {
        let axes = |a: i8, b: i8| {
            let r = Report::decode([0x83, 0, 0, 0, 0xff, a as u8, b as u8]).unwrap();
            (r.x, r.y)
        };
        assert_eq!(axes(0, 0), (0, 0));
        for a in 1..=127 {
            let (x, y) = axes(a, 0);
            assert!(x > 0);
            assert_eq!(x, y);
            assert_eq!(axes(0, a), (-x, y));
            assert_eq!(axes(-a, 0), (-x, -y));
            let (x, y) = axes(a, a - 1);
            assert!(x > 0 && y >= x);
            assert_eq!(axes(a - 1, a), (-x, y));
        }
    }

    #[test]
    fn diagonal_axes_and_digital_triggers() {
        for (a, b, signs) in [
            (90, -90, (1, 0)),
            (90, 90, (0, 1)),
            (-90, 90, (-1, 0)),
            (-90, -90, (0, -1)),
        ] {
            let r = Report::decode([0x80, 0, 0, 0, 0xff, a as u8, b as u8]).unwrap();
            assert_eq!((r.x.signum(), r.y.signum()), signs);
        }
        for bits in [0, 2, 4, 6] {
            let mut pad = Gamepad {
                buttons: 123,
                ..Gamepad::default()
            };
            Report::decode([0x81, bits, 0, 0, 0xff, 0, 0])
                .unwrap()
                .apply(&mut pad, &mut Sticks::new());
            assert_eq!(pad.buttons, 123);
            assert_eq!(pad.lt, if bits & 4 != 0 { 65535 } else { 0 });
            assert_eq!(pad.rt, if bits & 2 != 0 { 65535 } else { 0 });
        }
        assert_eq!(
            Report::decode([0x80, 0, 0, 0, 255, 128, 128]).unwrap().y,
            -256
        );
        assert!(Report::decode([0xff; 7]).is_none());
        assert!(Report::decode([0x80; 7]).is_none());
    }
}
