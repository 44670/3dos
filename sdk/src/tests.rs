use crate::input::{Calibration, InputState, STALE_US, Sample, TOUCH};

fn sample(x: u16, y: u16) -> Sample {
    let mut frame = [0; 52];
    for (i, n) in [(0, x), (10, y), (36, 1024), (20, 3072)] {
        frame[i..i + 2].copy_from_slice(&n.to_be_bytes());
    }
    Sample::Fresh(frame)
}

#[test]
fn input_transitions_and_stale_adc_across_wrap() {
    let mut input = InputState::new();
    let t = u32::MAX - 5000;
    let a = input.scan(!1, sample(2048, 4095), t);
    assert_eq!((a.held, a.pressed, a.released), (TOUCH | 1, TOUCH | 1, 0));
    assert_eq!((a.x, a.y, a.circle_x, a.circle_y), (160, 239, 1024, 1024));
    let b = input.scan(!2, Sample::Waiting, t.wrapping_add(16000));
    assert_eq!((b.held, b.pressed, b.released, b.adc), (TOUCH | 2, 2, 1, 2));
    assert_eq!(b.x, a.x);
    let c = input.scan(!2, Sample::Waiting, t.wrapping_add(STALE_US));
    assert_eq!((c.held, c.pressed, c.released, c.x), (2, 0, TOUCH, 0));
    let d = input.scan(!0, Sample::Offline, 0);
    assert_eq!((d.held, d.released, d.adc), (0, 2, 0));
    assert_eq!(input.scan(0, sample(0x1000, 1234), 42).held, 4095);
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
        let a = input.scan(!0, sample(x, y), 0);
        assert_eq!((a.x, a.y), (px, py));
    }
}
