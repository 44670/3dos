# SPDX-License-Identifier: GPL-3.0-only
RULES := Makefile 3ds/targets.mk
SHELL := /bin/bash
.DELETE_ON_ERROR:

DEVKITARM ?= /opt/devkitpro/devkitARM
CROSS ?= $(DEVKITARM)/bin/arm-none-eabi-
PYTHON ?= python3
NIGHTLY ?= nightly
WEMU_REV ?= HEAD
CARGO := cargo +$(NIGHTLY)
OUT := build
export TMPDIR := $(abspath tmp)
export CARGO_TARGET_DIR := $(abspath $(OUT)/cargo)
export PYTHONDONTWRITEBYTECODE := 1
ARM9 := armv5te-none-eabi
ARM11 := armv6-none-eabihf
CARGO_OPTS := build --release -Zbuild-std=core -Zbuild-std-features=compiler-builtins-mem
CFLAGS := -mcpu=mpcore -marm -mfpu=vfp -mfloat-abi=hard -ffreestanding -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections -mno-unaligned-access -Wa,--noexecstack -Os -Wall -Wextra
COMMON := 3ds/Cargo.toml 3ds/Cargo.lock $(RULES) 3ds/build.rs 3ds/boot/mail.rs
FAT := 3ds/vendor/fatfs
FAT_OBJS := $(OUT)/ff.o $(OUT)/menu.o
SDK_FAT_OBJS := $(OUT)/sdk-ff.o $(OUT)/sdk-menu.o
ARM11_INPUTS := $(COMMON) $(wildcard 3ds/boot/arm11/*.rs 3ds/boot/arm11/*.S 3ds/boot/arm11/*.ld 3ds/boot/arm11/debug/*) 3ds/sdk/src/audio.rs 3ds/sdk/src/font.rs
SDK_SHARED := 3ds/boot/mail.rs $(addprefix 3ds/boot/arm11/,image.rs tmio.rs debug_abi.rs hw.rs backlight.rs i2c.rs i2c_policy.rs barrier.rs service.rs worker.rs power.rs display.rs)
ARM11_FLAGS := -Ctarget-cpu=mpcore -Clink-arg=-T$(abspath 3ds/boot/arm11/link.ld) -Cpanic=abort
# File locations from build-std can survive stripping in static libraries.
SDK_RUSTFLAGS = -Ctarget-cpu=mpcore -Cpanic=abort -Cdebuginfo=0 \
    --remap-path-prefix=$(CURDIR)=. \
    --remap-path-prefix=$(shell rustc +$(NIGHTLY) --print sysroot)=/rust

.PHONY: 3ds all test sd kit check fmt sdk portable source install-udev release check-release race
3ds: all
all: $(OUT)/3dos.firm $(OUT)/demo.3dox $(OUT)/hello.3dox $(OUT)/menu.3dox

# Install on the Linux computer that owns the USB device.
install-udev: 3ds/tools/99-3dos.rules
	getent group plugdev >/dev/null
	sudo install -o root -g root -m 0644 $< /etc/udev/rules.d/99-3dos.rules
	sudo udevadm control --reload-rules
	sudo udevadm trigger --action=change --settle --subsystem-match=usb --attr-match=idVendor=cafe --attr-match=idProduct=3d05 --attr-match=manufacturer=3DOS

D3_SDK := $(OUT)/sdk
D3_APP := hello
D3_DEBUG := 1
D3_SOURCES := 3ds/examples/keys/main.c 3ds/examples/keys/orbit.c
D3_HEADERS := 3ds/examples/keys/orbit.h 3ds/examples/controls.h
D3_CFLAGS := -Werror
include 3ds/sdk/3dos.mk

SDK_LIB := $(D3_SDK)/lib/lib3dos.a
SDK_DEBUG_LIB := $(D3_SDK)/lib/lib3dos-debug.a
SDK_INDEXED_LIB := $(D3_SDK)/lib/lib3dos-indexed.a
SDK_INDEXED_DEBUG_LIB := $(D3_SDK)/lib/lib3dos-indexed-debug.a
SDK_CRT := $(D3_SDK)/lib/crt0.o $(D3_SDK)/lib/crt0-debug.o
CORE_INPUTS := Cargo.toml Cargo.lock sdk/Cargo.toml sdk/README.md $(wildcard sdk/src/*.rs)
sdk: $(D3_FILES) $(D3_PACK) $(D3_SDK)/tools/transfer.py $(D3_SDK)/tools/transfer.3dox $(SDK_LIB) $(SDK_DEBUG_LIB) $(SDK_CRT) source
.PHONY: sdk-indexed
sdk-indexed: $(SDK_INDEXED_LIB) $(SDK_INDEXED_DEBUG_LIB) $(D3_FILES) $(D3_PACK) $(SDK_CRT)

# Optional PICA example with its own authoring tools and portlibs.
race: $(D3_FILES) $(D3_PACK) $(SDK_LIB) $(SDK_DEBUG_LIB) $(SDK_CRT)
	$(MAKE) -C 3ds/examples/race
	cp 3ds/examples/race/build/race.3dox $(OUT)/race.3dox

portable: | $(OUT)
	$(PYTHON) 3ds/tools/kit.py $(OUT) --portable

source: | $(OUT)
	$(PYTHON) 3ds/tools/kit.py $(OUT) --source

# Cargo publishes all four variants under the same libthree_dos.a path.
$(SDK_DEBUG_LIB): | $(SDK_LIB)
$(SDK_INDEXED_LIB): | $(SDK_DEBUG_LIB)
$(SDK_INDEXED_DEBUG_LIB): | $(SDK_INDEXED_LIB)
$(SDK_LIB) $(SDK_DEBUG_LIB) $(SDK_INDEXED_LIB) $(SDK_INDEXED_DEBUG_LIB): 3ds/sdk/Cargo.toml 3ds/sdk/build.rs $(wildcard 3ds/sdk/src/*.rs 3ds/sdk/src/*.S) vendor/fusion-pixel/mono12.bin $(CORE_INPUTS) $(SDK_SHARED) $(SDK_FAT_OBJS) $(OUT)/newlib.o $(RULES) | $(OUT)
	mkdir -p $(@D)
	RUSTFLAGS="$(SDK_RUSTFLAGS)" \
	$(CARGO) $(CARGO_OPTS) --manifest-path 3ds/sdk/Cargo.toml --target $(ARM11) \
	    $(if $(findstring -indexed,$(@F)),--features indexed-font) $(if $(findstring -debug,$(@F)),--features usb-debug)
	$(CROSS)objcopy --strip-debug -D $(CARGO_TARGET_DIR)/$(ARM11)/release/libthree_dos.a $@
	$(CROSS)ar rcsD $@ $(SDK_FAT_OBJS) $(OUT)/newlib.o

$(OUT)/newlib.o $(SDK_FAT_OBJS): CFLAGS += -DD3_SDK_FS
$(OUT)/newlib.o: 3ds/sdk/src/newlib.c $(FAT)/ff.h $(FAT)/ffconf.h $(RULES) | $(OUT)
	$(CROSS)gcc $(CFLAGS) -I$(FAT) -Werror -c $< -o $@

$(SDK_CRT): 3ds/sdk/crt0.S 3ds/sdk/handoff.S $(RULES) | $(OUT)
	mkdir -p $(@D)
	$(CROSS)gcc $(CFLAGS) $(if $(findstring -debug,$@),-DD3_DEBUG) -c $< -o $@

$(D3_SCRIPT): 3ds/sdk/3dos.ld | $(OUT)
	mkdir -p $(@D)
	cp $< $@

$(D3_SDK)/include/3dos.h $(D3_SDK)/3dos.mk: $(D3_SDK)/%: 3ds/sdk/% | $(OUT)
	mkdir -p $(@D)
	cp $< $@

$(D3_SDK)/include/3dos_core.h $(D3_SDK)/include/3dos_input.h: $(D3_SDK)/include/%: sdk/include/% | $(OUT)
	mkdir -p $(@D)
	cp $< $@

$(D3_PACK) $(D3_SDK)/tools/transfer.py: $(D3_SDK)/tools/%: 3ds/tools/% | $(OUT)
	mkdir -p $(@D)
	cp $< $@

$(D3_SDK)/tools/transfer.3dox: $(OUT)/transfer.3dox
	mkdir -p $(@D)
	cp $< $@

$(OUT): | tmp
	mkdir -p $@

tmp:
	mkdir -p $@

FAT_INPUTS := $(FAT)/ff.c $(FAT)/ff.h $(FAT)/diskio.h $(FAT)/ffconf.h $(RULES)
$(OUT)/ff.o: $(FAT_INPUTS) | $(OUT)
	$(CROSS)gcc $(CFLAGS) -Wno-unused-function -I$(FAT) -c $< -o $@

$(OUT)/sdk-ff.o: 3ds/sdk/src/fatfs.c $(FAT_INPUTS) | $(OUT)
	$(CROSS)gcc $(CFLAGS) -Wno-unused-function -I$(FAT) -Werror -c $< -o $@

$(OUT)/menu.o $(OUT)/sdk-menu.o: 3ds/boot/arm11/menu.c $(FAT)/ff.h $(FAT)/diskio.h $(FAT)/ffconf.h $(RULES) | $(OUT)
	$(CROSS)gcc $(CFLAGS) -I$(FAT) -Werror -c $< -o $@

# A change to an external object or linker script must invalidate Cargo's last link.
$(OUT)/arm9.elf: $(COMMON) $(wildcard 3ds/boot/arm9/*) | $(OUT)
	RUSTFLAGS="-Ctarget-cpu=arm946e-s -Clink-arg=-T$(abspath 3ds/boot/arm9/link.ld) -Cpanic=abort" \
	$(CARGO) $(CARGO_OPTS) --manifest-path 3ds/Cargo.toml --bin arm9 --target $(ARM9)
	cp $(CARGO_TARGET_DIR)/$(ARM9)/release/arm9 $@

$(OUT)/arm11.elf: $(ARM11_INPUTS) $(FAT_OBJS) | $(OUT)
	RUSTFLAGS="$(ARM11_FLAGS) $(addprefix -Clink-arg=,$(abspath $(FAT_OBJS)))" \
	$(CARGO) $(CARGO_OPTS) --manifest-path 3ds/Cargo.toml --bin arm11 --target $(ARM11)
	cp $(CARGO_TARGET_DIR)/$(ARM11)/release/arm11 $@

$(OUT)/arm%.bin: $(OUT)/arm%.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/3dos.firm: $(OUT)/arm11.bin $(OUT)/arm9.bin 3ds/tools/firm.py
	$(PYTHON) 3ds/tools/firm.py $(OUT)

$(OUT)/demo.elf: 3ds/examples/demo.S 3ds/examples/demo.ld $(RULES) | $(OUT)
	$(CROSS)gcc $(CFLAGS) -nostdlib -Wl,-T3ds/examples/demo.ld $< -o $@

$(OUT)/irq_only.elf: 3ds/tests/irq_only.S 3ds/examples/demo.ld $(RULES) | $(OUT)
	$(CROSS)gcc $(CFLAGS) -nostdlib -Wl,-T3ds/examples/demo.ld $< -o $@

$(OUT)/demo.bin $(OUT)/irq_only.bin: $(OUT)/%.bin: $(OUT)/%.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/demo.3dox $(OUT)/irq_only.3dox: $(OUT)/%.3dox: $(OUT)/%.bin $(OUT)/%.elf 3ds/tools/d3ox.py
	$(PYTHON) 3ds/tools/d3ox.py pack $< $@ --bss-from-elf $(@:.3dox=.elf)

$(OUT)/menu.elf: D3_MENU := 1
$(OUT)/menu.elf: 3ds/examples/menu/labels.c 3ds/examples/menu/labels.h
$(OUT)/menu.elf: 3ds/examples/menu/main.c 3ds/examples/menu/settings.c 3ds/examples/menu/settings.h 3ds/examples/menu/subsystems.c 3ds/examples/menu/subsystems.h 3ds/examples/menu/sticks.c 3ds/examples/menu/sticks.h 3ds/examples/controls.h $(D3_FILES) $(D3_TARGET).mode $(RULES)
	$(D3_LINK)

$(OUT)/menu.bin: $(OUT)/menu.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/menu.3dox: $(OUT)/menu.bin $(OUT)/menu.elf $(D3_PACK)
	$(PYTHON) $(D3_PACK) pack $< $@ --bss-from-elf $(OUT)/menu.elf

sd: all
	$(PYTHON) 3ds/tools/firm.py $(OUT) --sd

kit: sd sdk portable $(OUT)/read.3dox $(OUT)/display.3dox
	$(PYTHON) 3ds/tools/kit.py $(OUT)

# Build the installable SD package in a fresh directory.
release: | $(OUT)
	$(PYTHON) 3ds/tools/release.py $(if $(WEMU),--wemu "$(WEMU)") --rev "$(WEMU_REV)" --nightly "$(NIGHTLY)"

check-release: release
	PYTHONPATH=3ds/tools:3ds/tests:$(UNICORN_PATH):$$PYTHONPATH $(PYTHON) 3ds/tests/check_release.py

$(OUT)/api.elf: D3_START := $(D3_SDK)/lib/crt0.o
$(OUT)/api.elf: D3_LIB := $(SDK_LIB)
$(OUT)/api.elf: 3ds/tests/api.c $(D3_SDK)/lib/crt0.o $(SDK_LIB) $(D3_SCRIPT) $(D3_INCLUDES) $(D3_SDK)/3dos.mk $(RULES)
	$(D3_LINK)

$(OUT)/api.bin: $(OUT)/api.elf
	$(CROSS)objcopy -O binary $< $@

$(OUT)/api.3dox: $(OUT)/api.bin $(OUT)/api.elf $(D3_PACK)
	$(PYTHON) $(D3_PACK) pack $< $@ --bss-from-elf $(OUT)/api.elf

$(OUT)/stdio.elf: D3_LDLIBS := -Wl,-u,d3_3ds_set_cpu_mode,-u,d3_exec,-u,d3_list_apps,-u,d3_3ds_set_top_mode,-u,d3_3ds_top_mode,-u,d3_screen_width,-u,d3_framebuffer,-u,d3_3ds_begin_frame,-u,exercise_writes,-u,buffer_save,-u,prepare_exit
$(OUT)/stdio.elf: D3_LDLIBS += -Wl,-u,d3_present $(foreach op,init submit wait fill transfer texture_copy present,-Wl,-u,d3_3ds_gpu_$(op))
$(OUT)/stdio.elf: D3_LDLIBS += -Wl,-u,d3_3ds_present_async,-u,d3_3ds_present_ready,-u,d3_3ds_present_due,-u,d3_3ds_set_swap_interval
$(OUT)/stdio.elf: D3_LDLIBS += -Wl,-u,d3_replace_file,-u,d3_recover_file,-u,d3_finish_file_recovery,-u,d3_read_file
$(OUT)/stdio.elf: D3_LDLIBS += -Wl,-u,exercise_saves
$(OUT)/stdio.elf: D3_LDLIBS += -Wl,-u,d3_3ds_is_800_240_supported,-u,d3_3ds_get_3d_slider,-u,d3_3ds_rtc_seconds
$(OUT)/stdio.elf: 3ds/tests/stdio.c $(D3_FILES) $(RULES)
	$(D3_LINK)

$(OUT)/scratch.elf: D3_CFLAGS += -O3
COMPUTE_TESTS := $(OUT)/mp $(OUT)/threads $(OUT)/preempt
$(OUT)/fbbench.elf $(addsuffix .elf,$(COMPUTE_TESTS)) $(OUT)/scratch.elf $(OUT)/cadence.elf $(OUT)/resfs.elf: $(OUT)/%.elf: 3ds/tests/%.c $(D3_FILES) $(RULES)
	$(D3_LINK)

# Link a Rust game directly with crt0 and the FatFs boundary. No libc.
RUST_EXAMPLES := $(OUT)/read $(OUT)/display $(OUT)/transfer
$(OUT)/transfer.elf: EXTRA_LINK := -Wl,--defsym=D3_PAYLOAD_BYTES=0x1000200
$(addsuffix .elf,$(RUST_EXAMPLES)): $(OUT)/%.elf: 3ds/sdk/examples/%.rs
RUST_EXAMPLES += $(OUT)/sdk_memory
$(OUT)/sdk_memory.elf: 3ds/tests/sdk_memory.rs
$(addsuffix .elf,$(RUST_EXAMPLES)): $(OUT)/%.elf: $(D3_FILES) $(SDK_FAT_OBJS) $(RULES)
	RUSTFLAGS="$(SDK_RUSTFLAGS)" \
	$(CARGO) $(CARGO_OPTS) --manifest-path 3ds/sdk/Cargo.toml --target $(ARM11) --features usb-debug --example $*
	$(CROSS)gcc $(CFLAGS) -nostdlib $(EXTRA_LINK) $(D3_PAGE_FLAGS) -Wl,-z,noexecstack,--gc-sections,-T$(D3_SCRIPT),-Map,$(@:.elf=.map) \
	    $(D3_START) -Wl,--start-group $(CARGO_TARGET_DIR)/$(ARM11)/release/examples/lib$*.a \
	    $(SDK_FAT_OBJS) -lgcc -Wl,--end-group -o $@

C_TESTS := $(OUT)/stdio $(OUT)/fbbench $(COMPUTE_TESTS) $(OUT)/scratch $(OUT)/cadence $(OUT)/resfs
$(addsuffix .elf,$(C_TESTS) $(RUST_EXAMPLES) $(OUT)/api): $(D3_TARGET).mode
$(addsuffix .bin,$(C_TESTS) $(RUST_EXAMPLES)): $(OUT)/%.bin: $(OUT)/%.elf
	$(CROSS)objcopy -O binary $< $@

$(addsuffix .3dox,$(C_TESTS) $(RUST_EXAMPLES)): $(OUT)/%.3dox: $(OUT)/%.bin $(OUT)/%.elf $(D3_PACK)
	$(PYTHON) $(D3_PACK) pack $< $@ --bss-from-elf $(@:.3dox=.elf)

# Set UNICORN_PATH to the directory containing the Python unicorn package if needed.
UNICORN_PATH ?= $(abspath tmp/test-tools)
test check: kit $(OUT)/irq_only.3dox $(OUT)/sdk_memory.3dox $(OUT)/api.3dox $(addsuffix .3dox,$(C_TESTS))
	cargo test --locked --offline
	$(CARGO) test --manifest-path 3ds/sdk/Cargo.toml --lib
	PYTHONPATH=3ds/tools:$(UNICORN_PATH):$$PYTHONPATH $(PYTHON) -m unittest discover -s 3ds/tests -v

fmt:
	cargo fmt --all
	cargo fmt --manifest-path 3ds/Cargo.toml --all
