SHELL := /bin/bash
.DELETE_ON_ERROR:
.DEFAULT_GOAL := all

DEVKITARM ?= /opt/devkitpro/devkitARM
CROSS ?= $(DEVKITARM)/bin/arm-none-eabi-
PYTHON ?= python3
NIGHTLY ?= nightly
WEMU ?= ../wemu
WEMU_REV ?= HEAD
CARGO := cargo +$(NIGHTLY)
OUT := build
export TMPDIR := $(abspath tmp)
export CARGO_TARGET_DIR := $(abspath $(OUT)/cargo)
USB_CARGO_TARGET_DIR := $(CARGO_TARGET_DIR)-usb
export PYTHONDONTWRITEBYTECODE := 1
ARM9 := armv5te-none-eabi
ARM11 := armv6-none-eabihf
CARGO_OPTS := build --release -Zbuild-std=core -Zbuild-std-features=compiler-builtins-mem
CFLAGS := -mcpu=mpcore -marm -mfpu=vfp -mfloat-abi=hard -ffreestanding -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections -mno-unaligned-access -Wa,--noexecstack -Os -Wall -Wextra
COMMON := Cargo.toml Cargo.lock Makefile build.rs boot/mail.rs
FAT := vendor/fatfs
FAT_OBJS := $(OUT)/ff.o $(OUT)/menu.o
SDK_FAT_OBJS := $(OUT)/sdk-ff.o $(OUT)/sdk-menu.o
ARM11_INPUTS := $(COMMON) $(wildcard boot/arm11/*.rs boot/arm11/*.S boot/arm11/*.ld boot/arm11/debug/*) sdk/src/audio.rs sdk/src/font.rs
SDK_SHARED := boot/mail.rs $(addprefix boot/arm11/,image.rs tmio.rs debug_abi.rs hw.rs backlight.rs i2c.rs barrier.rs service.rs power.rs display.rs)
ARM11_FLAGS := -Ctarget-cpu=mpcore -Clink-arg=-Tboot/arm11/link.ld -Cpanic=abort
# File locations from build-std can survive stripping in static libraries.
SDK_RUSTFLAGS = -Ctarget-cpu=mpcore -Cpanic=abort -Cdebuginfo=0 \
    --remap-path-prefix=$(CURDIR)=. \
    --remap-path-prefix=$(shell rustc +$(NIGHTLY) --print sysroot)=/rust

.PHONY: all test sd kit check fmt sdk portable source install-udev release check-release
all: $(OUT)/3dos.firm $(OUT)/3dos-usb.firm $(OUT)/demo.3dox $(OUT)/hello.3dox $(OUT)/menu.3dox

# Install on the Linux computer that owns the USB device.
install-udev: tools/99-3dos.rules
	getent group plugdev >/dev/null
	sudo install -o root -g root -m 0644 $< /etc/udev/rules.d/99-3dos.rules
	sudo udevadm control --reload-rules
	sudo udevadm trigger --action=change --settle --subsystem-match=usb --attr-match=idVendor=cafe --attr-match=idProduct=3d05 --attr-match=manufacturer=3DOS

D3_SDK := $(OUT)/sdk
D3_APP := hello
D3_DEBUG := 1
D3_SOURCES := examples/keys/main.c examples/keys/orbit.c
D3_HEADERS := examples/keys/orbit.h
D3_CFLAGS := -Werror
include sdk/3dos.mk

SDK_LIB := $(D3_SDK)/lib/lib3dos.a
SDK_DEBUG_LIB := $(D3_SDK)/lib/lib3dos-debug.a
SDK_CRT := $(D3_SDK)/lib/crt0.o $(D3_SDK)/lib/crt0-debug.o
PORTABLE := sdk/portable
PORTABLE_INPUTS := $(PORTABLE)/Cargo.toml $(PORTABLE)/README.md $(wildcard $(PORTABLE)/src/*.rs)
sdk: $(D3_FILES) $(D3_PACK) $(D3_SDK)/tools/transfer.py $(D3_SDK)/tools/transfer.3dox $(SDK_LIB) $(SDK_DEBUG_LIB) $(SDK_CRT) source

portable: | $(OUT)
	$(PYTHON) tools/kit.py $(OUT) --portable

source: | $(OUT)
	$(PYTHON) tools/kit.py $(OUT) --source

$(SDK_DEBUG_LIB): | $(SDK_LIB)
$(SDK_LIB) $(SDK_DEBUG_LIB): sdk/Cargo.toml sdk/Cargo.lock $(wildcard sdk/src/*.rs) vendor/fusion-pixel/mono12.bin $(PORTABLE_INPUTS) $(SDK_SHARED) $(SDK_FAT_OBJS) $(OUT)/newlib.o Makefile | $(OUT)
	mkdir -p $(@D)
	RUSTFLAGS="$(SDK_RUSTFLAGS)" \
	$(CARGO) $(CARGO_OPTS) --manifest-path sdk/Cargo.toml --target $(ARM11) $(if $(filter $(SDK_DEBUG_LIB),$@),--features usb-debug)
	$(CROSS)objcopy --strip-debug -D $(CARGO_TARGET_DIR)/$(ARM11)/release/libthree_dos.a $@
	$(CROSS)ar rcsD $@ $(SDK_FAT_OBJS) $(OUT)/newlib.o

$(OUT)/newlib.o $(SDK_FAT_OBJS): CFLAGS += -DD3_SDK_FS
$(OUT)/newlib.o: sdk/src/newlib.c $(FAT)/ff.h $(FAT)/ffconf.h Makefile | $(OUT)
	$(CROSS)gcc $(CFLAGS) -I$(FAT) -Werror -c $< -o $@

$(SDK_CRT): sdk/crt0.S sdk/handoff.S Makefile | $(OUT)
	mkdir -p $(@D)
	$(CROSS)gcc $(CFLAGS) $(if $(findstring -debug,$@),-DD3_DEBUG) -c $< -o $@

$(D3_SCRIPT): sdk/3dos.ld | $(OUT)
	mkdir -p $(@D)
	cp $< $@

$(D3_SDK)/include/3dos.h $(D3_SDK)/3dos.mk: $(D3_SDK)/%: sdk/% | $(OUT)
	mkdir -p $(@D)
	cp $< $@

$(D3_PACK) $(D3_SDK)/tools/transfer.py: $(D3_SDK)/tools/%: tools/% | $(OUT)
	mkdir -p $(@D)
	cp $< $@

$(D3_SDK)/tools/transfer.3dox: $(OUT)/transfer.3dox
	mkdir -p $(@D)
	cp $< $@

$(OUT): | tmp
	mkdir -p $@

tmp:
	mkdir -p $@

$(OUT)/ff.o $(OUT)/sdk-ff.o: $(FAT)/ff.c $(FAT)/ff.h $(FAT)/diskio.h $(FAT)/ffconf.h Makefile | $(OUT)
	$(CROSS)gcc $(CFLAGS) -Wno-unused-function -I$(FAT) -c $< -o $@

$(OUT)/menu.o $(OUT)/sdk-menu.o: boot/arm11/menu.c $(FAT)/ff.h $(FAT)/diskio.h $(FAT)/ffconf.h Makefile | $(OUT)
	$(CROSS)gcc $(CFLAGS) -I$(FAT) -Werror -c $< -o $@

# A change to an external object or linker script must invalidate Cargo's last link.
$(OUT)/arm9.elf: $(COMMON) $(wildcard boot/arm9/*) | $(OUT)
	RUSTFLAGS="-Ctarget-cpu=arm946e-s -Clink-arg=-Tboot/arm9/link.ld -Cpanic=abort" \
	$(CARGO) $(CARGO_OPTS) --bin arm9 --target $(ARM9)
	cp $(CARGO_TARGET_DIR)/$(ARM9)/release/arm9 $@

$(OUT)/arm11.elf: $(ARM11_INPUTS) $(FAT_OBJS) | $(OUT)
	RUSTFLAGS="$(ARM11_FLAGS) $(addprefix -Clink-arg=,$(abspath $(FAT_OBJS)))" \
	$(CARGO) $(CARGO_OPTS) --bin arm11 --target $(ARM11)
	cp $(CARGO_TARGET_DIR)/$(ARM11)/release/arm11 $@

# Use sibling directories. A parallel cold build may still be creating the
# ordinary target directory when Cargo tries to stage the USB target.
$(OUT)/arm11-usb.elf: $(filter-out boot/arm11/sd.rs boot/arm11/tmio.rs,$(ARM11_INPUTS)) | $(OUT)
	RUSTFLAGS="$(ARM11_FLAGS)" $(CARGO) $(CARGO_OPTS) --bin arm11 --target $(ARM11) \
		--features usb-only --target-dir $(USB_CARGO_TARGET_DIR)
	cp $(USB_CARGO_TARGET_DIR)/$(ARM11)/release/arm11 $@

$(OUT)/arm%.bin: $(OUT)/arm%.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/3dos.firm: $(OUT)/arm11.bin
$(OUT)/3dos-usb.firm: $(OUT)/arm11-usb.bin
$(OUT)/3dos.firm $(OUT)/3dos-usb.firm: $(OUT)/arm9.bin tools/firm.py
	$(PYTHON) tools/firm.py $(OUT) --only $(@F)

$(OUT)/demo.elf: examples/demo.S examples/demo.ld Makefile | $(OUT)
	$(CROSS)gcc $(CFLAGS) -nostdlib -Wl,-Texamples/demo.ld $< -o $@

$(OUT)/irq_only.elf: tests/irq_only.S examples/demo.ld Makefile | $(OUT)
	$(CROSS)gcc $(CFLAGS) -nostdlib -Wl,-Texamples/demo.ld $< -o $@

$(OUT)/demo.bin $(OUT)/irq_only.bin: $(OUT)/%.bin: $(OUT)/%.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/demo.3dox $(OUT)/irq_only.3dox: $(OUT)/%.3dox: $(OUT)/%.bin $(OUT)/%.elf tools/d3ox.py
	$(PYTHON) tools/d3ox.py pack $< $@ --bss-from-elf $(@:.3dox=.elf)

$(OUT)/menu.elf: D3_MENU := 1
$(OUT)/menu.elf: examples/menu/main.c examples/menu/subsystems.c examples/menu/subsystems.h $(D3_FILES) $(D3_TARGET).mode Makefile
	$(D3_LINK)

$(OUT)/menu.bin: $(OUT)/menu.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/menu.3dox: $(OUT)/menu.bin $(OUT)/menu.elf $(D3_PACK)
	$(PYTHON) $(D3_PACK) pack $< $@ --bss-from-elf $(OUT)/menu.elf

sd: all
	$(PYTHON) tools/firm.py $(OUT) --sd

kit: sd sdk portable $(OUT)/read.3dox $(OUT)/display.3dox
	$(PYTHON) tools/kit.py $(OUT)

# Build the sole player download from the sources that will accompany it.
release: | $(OUT)
	$(PYTHON) tools/release.py --wemu "$(WEMU)" --rev "$(WEMU_REV)" --nightly "$(NIGHTLY)"

check-release: release
	PYTHONPATH=tools:tests:$(UNICORN_PATH):$$PYTHONPATH $(PYTHON) tests/check_release.py

$(OUT)/api.elf: D3_START := $(D3_SDK)/lib/crt0.o
$(OUT)/api.elf: D3_LIB := $(SDK_LIB)
$(OUT)/api.elf: tests/api.c $(D3_SDK)/lib/crt0.o $(SDK_LIB) $(D3_SCRIPT) $(D3_SDK)/include/3dos.h $(D3_SDK)/3dos.mk Makefile
	$(D3_LINK)

$(OUT)/api.bin: $(OUT)/api.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/api.3dox: $(OUT)/api.bin $(OUT)/api.elf $(D3_PACK)
	$(PYTHON) $(D3_PACK) pack $< $@ --bss-from-elf $(OUT)/api.elf

$(OUT)/stdio.elf: D3_LDLIBS := -Wl,-u,d3_exec,-u,d3_list_apps,-u,d3_set_top_mode,-u,d3_top_mode,-u,d3_screen_width,-u,d3_framebuffer,-u,d3_begin_frame,-u,exercise_writes,-u,buffer_save,-u,prepare_exit
$(OUT)/stdio.elf: tests/stdio.c $(D3_FILES) Makefile
	$(D3_LINK)

$(OUT)/fbbench.elf: tests/fbbench.c $(D3_FILES) Makefile
	$(D3_LINK)

# Link a Rust game directly with crt0 and the FatFs boundary. No libc.
RUST_EXAMPLES := $(OUT)/read $(OUT)/display $(OUT)/transfer
$(OUT)/transfer.elf: EXTRA_LINK := -Wl,--defsym=D3_PAYLOAD_BYTES=0x1000200
$(addsuffix .elf,$(RUST_EXAMPLES)): $(OUT)/%.elf: sdk/examples/%.rs
RUST_EXAMPLES += $(OUT)/sdk_memory
$(OUT)/sdk_memory.elf: tests/sdk_memory.rs
$(addsuffix .elf,$(RUST_EXAMPLES)): $(OUT)/%.elf: $(D3_FILES) $(SDK_FAT_OBJS) Makefile
	RUSTFLAGS="$(SDK_RUSTFLAGS)" \
	$(CARGO) $(CARGO_OPTS) --manifest-path sdk/Cargo.toml --target $(ARM11) --features usb-debug --example $*
	$(CROSS)gcc $(CFLAGS) -nostdlib $(EXTRA_LINK) -Wl,-z,noexecstack,--gc-sections,-T$(D3_SCRIPT),-Map,$(@:.elf=.map) \
	    $(D3_START) -Wl,--start-group $(CARGO_TARGET_DIR)/$(ARM11)/release/examples/lib$*.a \
	    $(SDK_FAT_OBJS) -lgcc -Wl,--end-group -o $@

$(OUT)/stdio.bin $(OUT)/fbbench.bin $(addsuffix .bin,$(RUST_EXAMPLES)): $(OUT)/%.bin: $(OUT)/%.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/stdio.3dox $(OUT)/fbbench.3dox $(addsuffix .3dox,$(RUST_EXAMPLES)): $(OUT)/%.3dox: $(OUT)/%.bin $(OUT)/%.elf $(D3_PACK)
	$(PYTHON) $(D3_PACK) pack $< $@ --bss-from-elf $(@:.3dox=.elf)

# Set UNICORN_PATH to the directory containing the Python unicorn package if needed.
UNICORN_PATH ?= $(abspath tmp/test-tools)
test check: kit $(OUT)/irq_only.3dox $(OUT)/sdk_memory.3dox $(OUT)/api.3dox $(OUT)/stdio.3dox $(OUT)/fbbench.3dox
	$(CARGO) test --manifest-path $(PORTABLE)/Cargo.toml --locked --offline
	$(CARGO) test --manifest-path sdk/Cargo.toml --lib
	PYTHONPATH=tools:$(UNICORN_PATH):$$PYTHONPATH $(PYTHON) -m unittest discover -s tests -v

fmt:
	cargo fmt --all
	cargo fmt --manifest-path sdk/Cargo.toml --all
