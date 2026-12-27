// SPDX-License-Identifier: GPL-3.0-only
//! Fixed I2C operations shared by the SDK and boot monitor. Keys are
//! control-flow checks against accidental calls. They are not secrets.

#[derive(Clone, Copy, PartialEq, Eq)]
pub struct Key(u32);

impl Key {
    pub const PANEL: Self = Self(0xd57a_c82e);
    pub const POWER_EVENT: Self = Self(0x87ac_62d9);
    pub const POWER_MASK: Self = Self(0x19d2_b74c);
    pub const LCD_OFF: Self = Self(0xa46b_d391);
    pub const POWER_OFF: Self = Self(0x6c95_38e2);
    pub const BARRIER: Self = Self(0x3e41_8b57);
    pub const CLOCK: Self = Self(0xc35a_7926);
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Action {
    ReadMcu,
    UnmaskPower,
    Shutdown,
}

/// Only these exact requests can reach a bus. The mask operation takes no
/// user data. The driver derives its one output byte from the current mask.
pub fn check_mcu(key: Key, reg: u8, read: usize, write: &[u8]) -> Option<Action> {
    match (key, reg, read, write) {
        (Key::PANEL, 0x08, 1, []) | (Key::PANEL, 0x7f, 19, []) => Some(Action::ReadMcu),
        (Key::POWER_EVENT, 0x10, 1, []) => Some(Action::ReadMcu),
        (Key::CLOCK, 0x30, 7, []) => Some(Action::ReadMcu),
        (Key::POWER_MASK, 0x18, 0, []) => Some(Action::UnmaskPower),
        (Key::LCD_OFF, 0x22, 0, [1]) | (Key::POWER_OFF, 0x20, 0, [1]) => Some(Action::Shutdown),
        _ => None,
    }
}

// The expander has two adjacent eight-bit ports. Reads are restricted
// to pins, output latch and direction. The IR LED pins must remain low.
pub fn check_barrier(key: Key, reg: u8, value: Option<u16>) -> bool {
    key == Key::BARRIER
        && matches!(
            (reg, value),
            (0 | 2 | 6, None) | (6, Some(0)) | (2, Some(0..=0x1fff))
        )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mcu_allowlist_rejects_other_keys_commands_lengths_and_values() {
        let keys = [
            Key::PANEL,
            Key::POWER_EVENT,
            Key::POWER_MASK,
            Key::LCD_OFF,
            Key::POWER_OFF,
            Key::BARRIER,
            Key::CLOCK,
            Key(0),
            Key(u32::MAX),
        ];
        for key in keys {
            for reg in 0..=255 {
                for n in 0..=32 {
                    let expected = match (key, reg, n) {
                        (Key::PANEL, 8, 1)
                        | (Key::PANEL, 0x7f, 19)
                        | (Key::CLOCK, 0x30, 7)
                        | (Key::POWER_EVENT, 0x10, 1) => Some(Action::ReadMcu),
                        (Key::POWER_MASK, 0x18, 0) => Some(Action::UnmaskPower),
                        _ => None,
                    };
                    assert_eq!(check_mcu(key, reg, n, &[]), expected);
                    assert_eq!(check_mcu(key, reg, n + 1, &[1]), None);
                }
                for value in 0..=255 {
                    let allowed = value == 1
                        && matches!((key, reg), (Key::LCD_OFF, 0x22) | (Key::POWER_OFF, 0x20));
                    assert_eq!(
                        check_mcu(key, reg, 0, &[value]),
                        allowed.then_some(Action::Shutdown)
                    );
                }
                assert_eq!(check_mcu(key, reg, 0, &[1, 0, 0]), None);
                assert_eq!(check_mcu(key, reg, 0, &[1, 0]), None);
                assert_eq!(check_mcu(key, reg, 0, &[0, 0]), None);
                assert_eq!(
                    check_barrier(key, reg, None),
                    key == Key::BARRIER && matches!(reg, 0 | 2 | 6)
                );
                assert_eq!(
                    check_barrier(key, reg, Some(0)),
                    key == Key::BARRIER && matches!(reg, 2 | 6)
                );
                assert_eq!(
                    check_barrier(key, reg, Some(0x1fff)),
                    key == Key::BARRIER && reg == 2
                );
                assert!(!check_barrier(key, reg, Some(0x2000)));
            }
        }
    }
}
