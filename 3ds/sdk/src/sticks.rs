// SPDX-License-Identifier: GPL-3.0-only
//! The ABI uses XInput stick coordinates. The physical units stay in this backend.

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(C)]
pub struct Calibration {
    pub low: [i16; 2],
    pub center: [i16; 2],
    pub high: [i16; 2],
}

// Nominal travel, in ADC counts and projected C-stick counts respectively.
// These are fallbacks, not factory measurements.
pub const TRAVEL: [i16; 2] = [1280, 224];

impl Calibration {
    pub fn nominal(index: usize, [x, y]: [i16; 2]) -> Self {
        let span = TRAVEL[index];
        Self {
            low: [x - span, y - span],
            center: [x, y],
            high: [x + span, y + span],
        }
    }

    pub fn valid(self, index: usize) -> bool {
        let limit = [2048, 256][index];
        let span = i32::from(TRAVEL[index] / 2);
        (0..2).all(|i| {
            let center = i32::from(self.center[i]);
            self.low[i] >= -limit
                && self.high[i] <= limit
                && center.abs() <= i32::from(limit / 4)
                && center - i32::from(self.low[i]) >= span
                && i32::from(self.high[i]) - center >= span
        })
    }

    // Scale each side separately. One count away from center is always
    // nonzero. The game owns dead zones, diagonal clipping and response curves.
    pub fn map(self, xy: [i16; 2]) -> [i16; 2] {
        core::array::from_fn(|i| {
            let v = i32::from(xy[i]);
            let center = i32::from(self.center[i]);
            let low = i32::from(self.low[i]);
            let high = i32::from(self.high[i]);
            if v <= low {
                i16::MIN
            } else if v >= high {
                i16::MAX
            } else if v == center {
                0
            } else if v < center {
                ((v - center) * 32768 / (center - low)) as i16
            } else {
                ((v - center) * 32767 / (high - center)) as i16
            }
        })
    }
}

#[derive(Default)]
struct Startup {
    start: Option<u32>,
    first: u32,
    count: u32,
    sums: [i32; 2],
    low: [i16; 2],
    high: [i16; 2],
}

impl Startup {
    // Only the Circle Pad learns its center. The stability check is for
    // calibration only. It never filters or suppresses an input sample.
    fn observe(&mut self, now: u32, raw: Option<[i16; 2]>) -> Option<[i16; 2]> {
        let start = *self.start.get_or_insert(now);
        if now.wrapping_sub(start) >= 1_000_000 {
            return Some([0, 0]);
        }
        let xy = raw?;
        if xy.iter().any(|v| v.unsigned_abs() > 160) {
            self.count = 0;
            return None;
        }
        if self.count == 0 || (0..2).any(|i| xy[i] - self.low[i] > 16 || self.high[i] - xy[i] > 16)
        {
            self.first = now;
            self.count = 0;
            self.sums = [0; 2];
            self.low = xy;
            self.high = xy;
        }
        for (i, value) in xy.into_iter().enumerate() {
            self.low[i] = self.low[i].min(value);
            self.high[i] = self.high[i].max(value);
            self.sums[i] += i32::from(value);
        }
        self.count += 1;
        if self.count < 6 || now.wrapping_sub(self.first) < 80_000 {
            return None;
        }
        let n = self.count as i32;
        Some(
            self.sums
                .map(|sum| ((sum + sum.signum() * (n / 2)) / n) as i16),
        )
    }
}

pub struct Sticks {
    pub axes: [Calibration; 2],
    pub raw: [Option<[i16; 2]>; 2],
    manual: [bool; 2],
    startup: Option<Startup>,
}

impl Sticks {
    pub fn new() -> Self {
        Self {
            axes: [
                Calibration::nominal(0, [0; 2]),
                Calibration::nominal(1, [0; 2]),
            ],
            raw: [None; 2],
            manual: [false; 2],
            startup: Some(Startup::default()),
        }
    }

    pub fn install(&mut self, index: usize, calibration: Option<Calibration>) {
        self.manual[index] = calibration.is_some();
        self.axes[index] = calibration.unwrap_or_else(|| Calibration::nominal(index, [0; 2]));
        if index == 0 {
            self.startup = calibration.is_none().then(Startup::default);
        }
    }

    pub fn reload(&mut self, profiles: Profiles) {
        // Drop removed profiles without restarting automatic calibration on
        // every directory refresh.
        for (index, profile) in profiles.into_iter().enumerate() {
            if self.manual[index] || profile.is_some() {
                self.install(index, profile);
            }
        }
    }

    pub fn circle(&mut self, now: u32, fresh: Option<[i16; 2]>) {
        self.raw[0] = fresh;
        if let Some(learn) = &mut self.startup
            && let Some(center) = learn.observe(now, fresh)
        {
            self.axes[0] = Calibration::nominal(0, center);
            self.startup = None;
        }
    }
}

pub type Profiles = [Option<Calibration>; 2];

fn encode(profiles: Profiles) -> [u8; 32] {
    let mut data = [0; 32];
    data[..4].copy_from_slice(b"D3S1");
    for (record, slot) in data[4..28].chunks_exact_mut(12).zip(profiles) {
        let Some(cal) = slot else { continue };
        let values = [cal.low, cal.center, cal.high].into_iter().flatten();
        for (out, value) in record.chunks_exact_mut(2).zip(values) {
            out.copy_from_slice(&value.to_le_bytes());
        }
    }
    let crc = crate::image::crc32(0, &data[..28]);
    data[28..].copy_from_slice(&crc.to_le_bytes());
    data
}

fn decode(data: &[u8; 32]) -> Profiles {
    if &data[..4] != b"D3S1" || data[28..] != crate::image::crc32(0, &data[..28]).to_le_bytes() {
        return [None; 2];
    }
    core::array::from_fn(|index| {
        let r = &data[4 + index * 12..];
        let word = |i: usize| i16::from_le_bytes([r[i], r[i + 1]]);
        let cal = Calibration {
            low: [word(0), word(2)],
            center: [word(4), word(6)],
            high: [word(8), word(10)],
        };
        cal.valid(index).then_some(cal)
    })
}

#[cfg(target_arch = "arm")]
pub mod file {
    use super::{Calibration, Profiles, decode, encode};
    use crate::fs::{self, Error, File};

    const PATH: &str = "/3dos/sticks.bin";
    const NEW: &str = "/3dos/sticks.tmp";
    const OLD: &str = "/3dos/sticks.bak";

    fn read(path: &str) -> Result<Profiles, Error> {
        let mut file = File::open(path)?;
        let mut data = [0; 32];
        if file.len() == data.len() as u32 {
            file.read_exact(&mut data)?;
        }
        file.close()?;
        Ok(decode(&data))
    }

    pub fn load() -> Profiles {
        read(PATH).unwrap_or_default()
    }

    pub fn save(index: usize, cal: Option<Calibration>) -> Result<(), Error> {
        fs::with_mount(|| {
            // Read both records again to preserve the other stick, including
            // settings saved on a New 3DS while the card is in an Old model.
            let (mut profiles, exists) = match read(PATH) {
                Ok(saved) => (saved, true),
                Err(Error::NotFound) => ([None; 2], false),
                Err(err) => return Err(err),
            };
            profiles[index] = cal;
            if profiles == [None; 2] {
                return if exists { fs::remove(PATH) } else { Ok(()) };
            }
            let mut temp = File::create_new(NEW)?;
            let result = (|| {
                temp.write_all(&encode(profiles))?;
                temp.sync_all()?;
                temp.close()?;
                if read(NEW)? != profiles {
                    return Err(Error::Io);
                }
                if exists {
                    fs::rename(PATH, OLD)?;
                }
                if let Err(error) = fs::rename(NEW, PATH) {
                    if exists {
                        fs::rename(OLD, PATH)?;
                    }
                    return Err(error);
                }
                if exists {
                    fs::remove(OLD)?;
                }
                Ok(())
            })();
            if result.is_err() {
                let _ = fs::remove(NEW);
            }
            result
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn endpoints_are_independent_and_no_samples_are_lost_near_zero() {
        let cal = Calibration {
            low: [-850, -1250],
            center: [90, -68],
            high: [1150, 1350],
        };
        assert!(cal.valid(0));
        assert_eq!(cal.map(cal.low), [i16::MIN; 2]);
        assert_eq!(cal.map(cal.high), [i16::MAX; 2]);
        assert_eq!(cal.map(cal.center), [0; 2]);
        assert_eq!(cal.map([-380, 641]), [-16384, 16383]);
        assert_eq!(cal.map([-2047, 2047]), [i16::MIN, i16::MAX]);
        for i in 0..2 {
            let mut previous = i16::MIN;
            let mut xy = cal.center;
            for v in (cal.low[i] + 1)..=cal.high[i] {
                xy[i] = v;
                let value = cal.map(xy)[i];
                assert!(value > previous);
                assert_eq!(value.signum(), (v - cal.center[i]).signum());
                previous = value;
            }
        }
    }

    #[test]
    fn circle_pad_finds_a_stable_center_after_a_spike_then_locks() {
        let mut sticks = Sticks::new();
        let start = u32::MAX - 55_000;
        sticks.circle(start, Some([-19, 2047]));
        for (n, x) in [12, 10, 11, 9, 10, 8].into_iter().enumerate() {
            sticks.circle(start.wrapping_add(17_000 * (n as u32 + 1)), Some([x, -41]));
        }
        assert_eq!(sticks.axes[0].center, [10, -41]);
        for i in 0..100 {
            sticks.circle(100_000 + i * 16_000, Some([50, 35]));
        }
        assert_eq!(sticks.axes[0].center, [10, -41]);
        assert_eq!(sticks.axes[1].center, [0, 0]);
    }

    #[test]
    fn unstable_or_missing_samples_expire_at_one_second() {
        for mode in 0..3 {
            let mut sticks = Sticks::new();
            for i in 0..60 {
                let raw = match mode {
                    0 => Some([1000, 9]),
                    1 => Some([if i % 2 == 0 { 90 } else { -90 }, 0]),
                    _ => None,
                };
                sticks.circle(i * 16_000, raw);
            }
            assert!(sticks.startup.is_some());
            for n in 0..30 {
                sticks.circle(1_000_000 + n * 16_000, Some([33, -25]));
            }
            assert!(sticks.startup.is_none());
            assert_eq!(sticks.axes[0].center, [0, 0]);
        }
    }

    #[test]
    fn file_validates_each_stick_and_manual_offsets_win() {
        let mut sticks = Sticks::new();
        let circle = Calibration::nominal(0, [42, -7]);
        let right = Calibration::nominal(1, [-5, 8]);
        let both = [Some(circle), Some(right)];
        let mut file = encode(both);
        assert_eq!(decode(&file), both);
        file[13] ^= 1;
        assert_eq!(decode(&file), [None; 2]);
        let mut bad = circle;
        bad.low[0] = bad.center[0];
        assert_eq!(
            decode(&encode([Some(bad), Some(right)])),
            [None, Some(right)]
        );
        sticks.reload(both);
        for i in 0..80 {
            sticks.circle(i * 16_000, Some([22, 4]));
        }
        assert_eq!(sticks.axes[0], circle);
        assert_eq!(sticks.axes[1].map([-5, 8]), [0, 0]);
        sticks.reload([None; 2]);
        assert_eq!(sticks.axes[1].center, [0; 2]);
        for i in 0..6 {
            sticks.circle(2_000_000 + i * 17_000, Some([22, 4]));
        }
        sticks.reload([None; 2]);
        assert_eq!(sticks.axes[0].center, [22, 4]);
        assert!(sticks.startup.is_none());
    }
}
