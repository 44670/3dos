// SPDX-License-Identifier: MIT OR GPL-3.0-only

/// Return the newly pressed and newly released bits, respectively.
/// Both arguments are active-high masks supplied by the platform.
pub const fn button_edges(previous: u32, current: u32) -> (u32, u32) {
    let changed = previous ^ current;
    (changed & current, changed & previous)
}

/// A raw axis with independently chosen, optionally reversed endpoints.
#[derive(Debug, Clone, Copy)]
pub struct Axis {
    start: u16,
    end: u16,
}

impl Axis {
    /// Equal endpoints cannot define a scale.
    pub const fn new(start: u16, end: u16) -> Option<Self> {
        if start == end {
            None
        } else {
            Some(Self { start, end })
        }
    }

    /// Clamp the reading and round it to the nearest value in 0..=last.
    pub fn map(self, raw: u16, last: u16) -> u16 {
        let value = raw.clamp(self.start.min(self.end), self.start.max(self.end));
        let distance = u32::from(self.start.abs_diff(value));
        let span = u32::from(self.start.abs_diff(self.end));
        ((distance * u32::from(last) + span / 2) / span) as u16
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn signed_direction_and_rounding() {
        assert!(Axis::new(5, 5).is_none());
        let axis = Axis::new(500, 100).unwrap();
        assert_eq!([600, 300, 99].map(|v| axis.map(v, 319)), [0, 160, 319]);
        let whole = Axis::new(0, u16::MAX).unwrap();
        assert_eq!(whole.map(u16::MAX, u16::MAX), u16::MAX);
        assert_eq!(whole.map(u16::MAX, 0), 0);
    }

    #[test]
    fn simultaneous_changes_do_not_repeat() {
        assert_eq!(button_edges(3, 6), (4, 1));
        assert_eq!(button_edges(6, 6), (0, 0));
        assert_eq!(button_edges(u32::MAX, 0), (0, u32::MAX));
    }
}
