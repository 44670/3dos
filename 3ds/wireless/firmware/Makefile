# SPDX-License-Identifier: GPL-3.0-only
# Build the station image without a board or platform SDK.
XTENSA ?= xtensa-esp32-elf-
FW_OUT ?= build
FW_SRC := $(dir $(lastword $(MAKEFILE_LIST)))
FW_FLAGS := -std=c11 -Wall -Wextra -Werror -Os -mno-longcalls -ffreestanding \
    -fno-builtin -fno-jump-tables -fno-tree-switch-conversion

.PHONY: station-firmware
station-firmware: $(FW_OUT)/wifi-station.bin
$(FW_OUT)/wifi-station.o: $(addprefix $(FW_SRC),station.c exchange.h Makefile)
	mkdir -p $(@D)
	$(XTENSA)gcc $(FW_FLAGS) -c $< -o $@
$(FW_OUT)/wifi-station.elf: $(FW_OUT)/wifi-station.o $(FW_SRC)station.ld
	$(XTENSA)ld --no-relax -T $(FW_SRC)station.ld $< -o $@
$(FW_OUT)/wifi-station.bin: $(FW_OUT)/wifi-station.elf
	$(XTENSA)objcopy -O binary -j .station $< $@
