// SPDX-License-Identifier: GPL-3.0-only
use crate::input::{Calibration, InputState, STALE_US, Sample};
use three_dos_core::{Input, Touch, abxy, button::*, capability};

fn sample(x: u16, y: u16) -> Sample {
    let mut frame = [0; 52];
    for (i, n) in [(0, x), (10, y), (36, 1024), (20, 3072)] {
        frame[i..i + 2].copy_from_slice(&n.to_be_bytes());
    }
    Sample::Fresh(frame)
}

fn scan(state: &mut InputState, held: u16, sample: Sample, now: u32) -> Input {
    let (stamp, pad, touch) = state.scan(!held, sample, now);
    Input::primary(stamp, pad, touch)
}

#[test]
fn physical_key_labels_and_primary_slots() {
    let mut input = InputState::new();
    for (i, expected) in [
        A, B, BACK, START, DPAD_RIGHT, DPAD_LEFT, DPAD_UP, DPAD_DOWN, RB, LB, X, Y,
    ]
    .into_iter()
    .enumerate()
    {
        let out = scan(&mut input, 1 << i, Sample::Offline, 1);
        assert_eq!(out.pad[0].buttons, expected);
        assert_eq!(out.pad[0].abxy_layout, abxy::NINTENDO);
        assert!(out.pad[0].connected);
        assert_eq!(out.pad[0].capabilities, 0);
        assert!(out.pad[1..].iter().all(|p| *p == Default::default()));
        assert_eq!(out.touch, [Touch::default(); 4]);
        assert!(out.reserved.iter().all(|b| *b == 0));
    }
    assert_eq!(
        scan(&mut input, 0xffff, Sample::Waiting, 1).pad[0].buttons,
        0xf33f
    );
}

#[test]
fn touch_identity_and_stale_adc_across_wrap() {
    let mut input = InputState::new();
    let t = u32::MAX - 5000;
    let a = scan(&mut input, 1, sample(2048, 4095), t);
    let point = a.touch[0].fingers[0];
    assert_eq!(a.pad[0].buttons, A);
    assert_eq!(a.pad[0].capabilities, capability::LEFT_STICK);
    assert_eq!(
        (point.x, point.y, a.pad[0].lx, a.pad[0].ly),
        (160, 239, 26213, 26213)
    );
    assert_eq!((point.raw_x, point.raw_y), (2048, 4095));
    assert!(a.touch[0].down && a.touch[0].fresh && !a.touch[0].click_down);
    assert_eq!(a.touch[0].count, 1);
    let b = scan(&mut input, 2, Sample::Waiting, t.wrapping_add(16000));
    assert_eq!(b.timestamp_us, u64::from(t) + 16000);
    assert_eq!(b.pad[0].buttons, B);
    assert!(!b.touch[0].fresh);
    assert_eq!(b.touch[0].fingers[0], point);
    let c = scan(&mut input, 0, sample(10, 20), t.wrapping_add(20000));
    assert_eq!(c.touch[0].fingers[0].id, point.id);
    let d = scan(
        &mut input,
        0,
        Sample::Waiting,
        t.wrapping_add(20000 + STALE_US as u32),
    );
    assert!(d.touch[0].connected && !d.touch[0].down);
    assert_eq!((d.pad[0].lx, d.pad[0].ly, d.touch[0].count), (0, 0, 0));
    let e = scan(&mut input, 0, sample(10, 20), 140000);
    assert_ne!(e.touch[0].fingers[0].id, point.id);
    assert!(!scan(&mut input, 0, sample(0x1000, 0), 150000).touch[0].down);
    let f = scan(&mut input, 0, sample(0, 0), 160000);
    assert_ne!(f.touch[0].fingers[0].id, e.touch[0].fingers[0].id);
    assert!(!scan(&mut input, 0, Sample::Offline, 161000).touch[0].connected);
    assert!(!scan(&mut input, 0, Sample::Waiting, 162000).touch[0].down);
}

#[test]
fn full_stick_range_and_no_dead_zone() {
    let mut state = InputState::new();
    for (raw, x, y) in [
        (0, 32767, -32768),
        (2048, 0, 0),
        (2049, -25, 25),
        (4095, -32768, 32767),
    ] {
        let Sample::Fresh(mut bytes) = sample(0x1000, 0) else {
            unreachable!()
        };
        for offset in [20, 36] {
            bytes[offset..offset + 2].copy_from_slice(&(raw as u16).to_be_bytes());
        }
        let pad = scan(&mut state, 0, Sample::Fresh(bytes), 44).pad[0];
        assert_eq!((pad.lx, pad.ly), (x, y));
        assert_eq!((pad.rx, pad.ry, pad.lt, pad.rt), (0, 0, 0, 0));
    }
}

#[test]
fn calibration_handles_reversed_and_clipped_axes() {
    let mut input = InputState::new();
    assert!(Calibration::new(22, 22, 250, 3072).is_none());
    assert!(Calibration::new(0, 4095, 0, 4096).is_none());
    input.cal = Calibration::new(3800, 200, 400, 3600).unwrap();
    for (x, y, px, py) in [
        (3800, 100, 0, 0),
        (0, 4095, 319, 239),
        (2000, 2000, 160, 120),
    ] {
        let a = scan(&mut input, 0, sample(x, y), 0).touch[0].fingers[0];
        assert_eq!((a.x, a.y), (px, py));
    }
}
