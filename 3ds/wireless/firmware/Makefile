# SPDX-License-Identifier: GPL-3.0-only
# One flat BMI image. No board data, credentials or ARM tools are required.
XTENSA ?= xtensa-esp32-elf-
FW_OUT ?= build
FLAGS := -std=gnu11 -Wall -Wextra -Werror -Os -mno-longcalls -ffreestanding \
    -fno-builtin -fno-jump-tables -fno-tree-switch-conversion -fno-strict-aliasing
OBJECTS := $(addprefix $(FW_OUT)/,entry.o firmware.o transmit.o station.o)
.PHONY: all
.DELETE_ON_ERROR:
all: $(FW_OUT)/wifi.bin
$(OBJECTS): Makefile layout.h exchange.h chip.h rates.h
$(FW_OUT)/%.o: %.c
	mkdir -p $(@D)
	$(XTENSA)gcc $(FLAGS) -c $< -o $@
$(FW_OUT)/entry.o: entry.S
	mkdir -p $(@D)
	$(XTENSA)gcc -c -Wa,--no-transform $< -o $@
$(FW_OUT)/wifi.elf: $(OBJECTS) station.ld
	$(XTENSA)ld --no-relax -T station.ld $(OBJECTS) -o $@
$(FW_OUT)/wifi.bin: $(FW_OUT)/wifi.elf
	$(XTENSA)objcopy -O binary -j .image $< $@
