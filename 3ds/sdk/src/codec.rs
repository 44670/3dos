// SPDX-License-Identifier: GPL-3.0-or-later
// Modified 2026-12-17. Codec setup and equalizer coefficients adapted from
// libn3ds (codec.c, hw_cal.c and spi.c). Original contributors include
// Sergi Granell, Paul LaMendola, derrek and profi200. See 3ds/sdk/NOTICE.md.
// Modified 2026-12-19. Drain the first conversion block after ADC startup.
//! The single TSC device combines the touch ADC, circle pad and audio DAC.
use crate::hw::*;
use crate::input::Sample;

const SPI_ROUTE: usize = 0x1014_01c0;
const SPI: usize = 0x1014_2800;
const I2S_CLOCK: usize = 0x1014_1220;
const I2S: usize = 0x1014_5000;
const GPIO2: usize = 0x1014_7010;
const TIMEOUT: u32 = 2_000;
type Transfer<T = ()> = Result<T, ()>;

pub struct Codec {
    page: Option<u8>,
    pub audio: bool,
    pub adc: bool,
    discard_first: bool,
    headphones: bool,
    stable_at: u32,
}

fn wait(port: usize, busy: u32) -> Transfer {
    let start = now();
    while read32(port) & busy != 0 {
        if elapsed(start, TIMEOUT) {
            return Err(());
        }
    }
    Ok(())
}

fn send(data: &[u8]) -> Transfer {
    wait(SPI, 0x8000)?;
    write32(SPI + 8, data.len() as u32);
    write32(SPI, 0xa005); // Send, chip select 0, 16 MHz.
    for block in data.chunks(32) {
        wait(SPI + 0x10, 1)?;
        for bytes in block.chunks(4) {
            let mut value = [0; 4];
            value[..bytes.len()].copy_from_slice(bytes);
            write32(SPI + 12, u32::from_le_bytes(value));
        }
    }
    wait(SPI, 0x8000)
}

fn receive(data: &mut [u8]) -> Transfer {
    write32(SPI + 8, data.len() as u32);
    write32(SPI, 0x8005);
    for block in data.chunks_mut(32) {
        wait(SPI + 0x10, 1)?;
        for bytes in block.chunks_mut(4) {
            let value = read32(SPI + 12).to_le_bytes();
            bytes.copy_from_slice(&value[..bytes.len()]);
        }
    }
    wait(SPI, 0x8000)
}

impl Codec {
    pub fn init() -> Self {
        write16(SPI_ROUTE, read16(SPI_ROUTE) | 2);
        write32(SPI + 0x18, 1);
        write32(SPI + 0x1c, 7);
        write8(I2S_CLOCK, 2);
        dsb();

        let mut chip = Self {
            page: None,
            audio: false,
            adc: false,
            discard_first: true,
            headphones: false,
            stable_at: 0,
        };
        if chip.write(100, 1, 1).is_ok() {
            chip.page = None;
            delay(40_000);
            chip.audio = chip.dac().is_ok();
            // A DAC lock timeout alone must not disable the ADC.
            chip.adc = chip.touch().is_ok();
            if chip.adc {
                // The first FIFO block after a warm start can straddle the
                // touch and Circle Pad channels. Never publish it to a game.
                let start = now();
                while matches!(chip.sample(), Sample::Waiting)
                    && chip.discard_first
                    && !elapsed(start, 4_000)
                {
                    delay(100);
                }
            }
        }
        chip
    }

    fn transfer(&mut self, tx: &[u8], rx: &mut [u8]) -> Transfer {
        let result = without_irq(|| {
            let result = send(tx).and_then(|()| if rx.is_empty() { Ok(()) } else { receive(rx) });
            // Leave chip select high even on timeout or before a warm return.
            write8(SPI + 4, 0);
            dsb();
            result
        });
        if result.is_err() {
            self.page = None;
        }
        result
    }

    fn select(&mut self, page: u8) -> Transfer {
        if self.page != Some(page) {
            self.transfer(&[0, page], &mut [])?;
            self.page = Some(page);
        }
        Ok(())
    }

    fn write(&mut self, page: u8, reg: u8, value: u8) -> Transfer {
        self.select(page)?;
        self.transfer(&[reg << 1, value], &mut [])
    }

    fn read(&mut self, page: u8, reg: u8) -> Transfer<u8> {
        self.select(page)?;
        let mut result = [0];
        self.transfer(&[(reg << 1) | 1], &mut result)?;
        Ok(result[0])
    }

    fn update(&mut self, page: u8, reg: u8, mask: u8, value: u8) -> Transfer {
        let previous = self.read(page, reg)?;
        self.write(page, reg, (previous & !mask) | (value & mask))
    }

    fn coefficients(&mut self, page: u8, reg: u8, data: &[i16]) -> Transfer {
        // The largest block is a cascade of five second-order filters.
        let mut bytes = [0; 51];
        bytes[0] = reg << 1;
        for (chunk, value) in bytes[1..].chunks_exact_mut(2).zip(data) {
            chunk.copy_from_slice(&value.to_be_bytes());
        }
        self.select(page)?;
        self.transfer(&bytes[..1 + data.len() * 2], &mut [])
    }

    fn eq(&mut self) -> Transfer {
        const FREE: [i16; 25] = [
            -12959, -8785, 32767, 8785, 12959, -12959, -8785, 32767, 8785, 12959, -12959, -8785,
            32767, 8785, 12959, 32767, 0, 0, 0, 0, 32767, 0, 0, 0, 0,
        ];
        const SP32: [i16; 15] = [
            32767, -27535, 22413, 30870, -29096, -14000, 30000, -14000, 0, 0, 32736, -16368, 0,
            16352, 0,
        ];
        const SP47: [i16; 15] = [
            32767, -28995, 25277, 31456, -30200, -14402, 30000, -14402, 0, 0, 32745, -16372, 0,
            16361, 0,
        ];
        const HP32: [i16; 15] = [
            32767, 0, 0, 0, 0, 32767, 0, 0, 0, 0, 32736, -16368, 0, 16352, 0,
        ];
        const HP47: [i16; 15] = [
            32767, 0, 0, 0, 0, 32767, 0, 0, 0, 0, 32745, -16372, 0, 16361, 0,
        ];
        for (page, start) in [(9, 2), (9, 8), (10, 2)] {
            self.coefficients(page, start, &[32767, 0, 0])?;
        }
        for (page, start) in [(8, 12), (8, 76), (10, 12)] {
            self.coefficients(page, start, &FREE)?;
        }
        for (page, low, high) in [(11, &HP32, &HP47), (12, &SP32, &SP47)] {
            for side in [0, 64] {
                self.coefficients(page, side + 2, low)?;
                self.coefficients(page, side + 32, high)?;
            }
        }
        Ok(())
    }

    fn route(&mut self, jack: bool) -> Transfer {
        self.update(100, 69, 0x30, if jack { 0x30 } else { 0x20 })?;
        self.headphones = jack;
        self.stable_at = now();
        Ok(())
    }

    fn dac(&mut self) -> Transfer {
        // Reference, PLL, jack detection and I2S dividers.
        self.select(0)?;
        self.write(100, 67, 0x11)?;
        self.update(101, 119, 1, 1)?;
        self.update(0, 57, 0x66, 0x66)?;
        self.write(101, 122, 1)?;
        self.update(100, 34, 0x18, 0x18)?;
        write32(GPIO2, read32(GPIO2) & !0x0100_0100);
        self.route(read8(GPIO2) & 1 != 0)?;
        self.update(100, 67, 0x80, 0)?;
        self.update(100, 67, 0x80, 0x80)?;
        self.write(0, 11, 0x87)?;
        self.update(100, 124, 1, 0)?;
        self.update(100, 49, 0x44, 0x44)?;
        self.write(0, 65, (-3i8) as u8)?;
        self.write(0, 66, (-3i8) as u8)?;
        self.write(100, 123, (-20i8) as u8)?;

        // Both serial ports must be disabled before their clock changes.
        write16(I2S, 0);
        write16(I2S + 2, 0);
        write16(I2S, 0xc800);
        write16(I2S + 2, 0xe000);
        self.update(101, 17, 0x1c, 0x10)?;
        self.write(100, 122, 0)?;
        self.write(100, 120, 0)?;
        self.update(0, 63, 0xc0, 0)?;
        self.write(0, 64, 0x0c)?;
        self.update(100, 119, 0x0c, 0x0c)?;
        // Allow both mute ramps to settle before replacing filter taps.
        // Some revisions only report this flag once the DAC is powered.
        let settling = now();
        while self.read(100, 38)? & 0xcc != 0xcc && !elapsed(settling, 100_000) {
            delay(1_000);
        }
        self.eq()?;

        self.update(100, 118, 0xc0, 0xc0)?;
        delay(10_000);
        let start = now();
        loop {
            let flags = self.read(100, 37)?;
            if flags != 0xff && flags & 0x88 == 0x88 {
                break;
            }
            if elapsed(start, 100_000) {
                return Err(());
            }
            delay(1_000);
        }
        self.write(101, 10, 0x0a)?;
        self.update(0, 63, 0xc0, 0xc0)?;
        self.write(0, 64, 0)?;
        self.update(100, 119, 0x0c, 0)?;
        // Track the console volume slider. Keep CSND muted until setup finishes.
        self.update(0, 116, 0x80, 0x80)?;
        let early = self.read(0, 2)? & 15 <= 1 && self.read(0, 3)? & 0x70 <= 0x20;
        self.write(101, 11, if early { 0x3c } else { 0x1c })?;
        self.write(101, 12, 4)?;
        self.write(101, 22, 0)?;
        self.write(101, 23, 0)?;
        self.update(101, 17, 0xc0, 0xc0)?;
        for reg in [18, 19] {
            self.write(101, reg, 6)?;
        }
        for reg in [27, 28] {
            self.write(101, reg, 7)?;
        }
        delay(38_000);
        Ok(())
    }

    fn touch(&mut self) -> Transfer {
        // Stop sampling, set precharge, sense, settling and sampling cadence,
        // then enable all four ADC inputs.
        for (reg, value) in [
            (36, 0x98),
            (38, 0),
            (37, 0x43),
            (36, 0x18),
            (23, 0x43),
            (25, 0x69),
            (27, 0x80),
            (39, 0x11),
            (38, 0xec),
            (36, 0x18),
            (37, 0x53),
        ] {
            self.write(103, reg, value)?;
        }
        self.update(103, 38, 0x80, 0x80)?;
        self.update(103, 36, 0x80, 0)?;
        self.update(103, 37, 0x3c, 0x10)
    }

    pub fn sample(&mut self) -> Sample {
        if self.audio {
            let jack = read8(GPIO2) & 1 != 0;
            if jack == self.headphones {
                self.stable_at = now();
            } else if elapsed(self.stable_at, 75_000) {
                let _ = self.route(jack);
            }
        }
        if !self.adc {
            return Sample::Offline;
        }
        let status = match self.read(103, 38) {
            Ok(0xff) => return Sample::Offline,
            Ok(v) => v,
            Err(_) => return Sample::Offline,
        };
        if status & 2 != 0 {
            return Sample::Waiting;
        }
        let mut frame = [0; 52];
        if self
            .select(251)
            .and_then(|()| self.transfer(&[3], &mut frame))
            .is_err()
        {
            return Sample::Offline;
        }
        // A slow ADC can deliver the first block after the startup timeout.
        if core::mem::take(&mut self.discard_first) {
            return Sample::Waiting;
        }
        // A floating or grounded SPI line must not synthesize a pen press.
        if frame == [0; 52] || frame == [0xff; 52] {
            return Sample::Offline;
        }
        Sample::Fresh(frame)
    }
}
