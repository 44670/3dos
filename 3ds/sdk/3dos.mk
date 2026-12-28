# SPDX-License-Identifier: GPL-3.0-only
# Include from an application Makefile after setting D3_APP and D3_SOURCES.
ifndef D3_SDK
D3_SDK := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
endif
D3_APP ?= app
D3_DEBUG ?= 0
D3_INDEXED_FONT ?= 0
D3_MENU ?= 0
D3_SMALL_PAGES ?= 0
D3_WIRELESS ?= none
# Files for the ResourceFS, as NAME=FILE. They stay on the SD card.
D3_RESOURCES ?=
D3_SOURCES ?= $(filter-out $(D3_WIFI_SOURCES),$(wildcard *.c))
D3_HEADERS ?= $(wildcard *.h)
D3_ICON ?= $(wildcard $(dir $(firstword $(D3_SOURCES)))$(D3_APP).icon)
D3_OUT ?= build
DEVKITARM ?= /opt/devkitpro/devkitARM
CROSS ?= $(DEVKITARM)/bin/arm-none-eabi-
PYTHON ?= python3
D3_FLAGS := -mcpu=mpcore -marm -mfpu=vfp -mfloat-abi=hard -mtp=soft \
    -mno-unaligned-access -ffreestanding -fno-builtin -ffunction-sections \
    -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables \
    -std=c11 -O2 -Wa,--noexecstack -Wall -Wextra -I$(D3_SDK)/include
D3_SUFFIX := $(if $(filter 1,$(D3_DEBUG)),-debug)
D3_FLAGS += $(if $(D3_SUFFIX),-g)
D3_START := $(D3_SDK)/lib/crt0$(D3_SUFFIX).o
D3_LIB := $(D3_SDK)/lib/lib3dos$(if $(filter 1,$(D3_INDEXED_FONT)),-indexed)$(D3_SUFFIX).a
D3_SCRIPT := $(D3_SDK)/lib/3dos.ld
D3_INCLUDES := $(D3_SDK)/include/3dos.h $(D3_SDK)/include/3dos_core.h $(D3_SDK)/include/3dos_input.h
D3_FILES := $(D3_START) $(D3_LIB) $(D3_SCRIPT) $(D3_INCLUDES) $(D3_SDK)/3dos.mk
D3_PACK := $(D3_SDK)/tools/d3ox.py
D3_TARGET := $(D3_OUT)/$(D3_APP)
D3_PAGE_FLAGS = -Wl,--defsym=D3_SMALL_PAGES=$(D3_SMALL_PAGES)
D3_LINK = $(CROSS)gcc $(D3_FLAGS) $(CPPFLAGS) $(D3_CFLAGS) -nostdlib $(D3_PAGE_FLAGS) \
    -Wl,-z,noexecstack,--gc-sections,--defsym=D3_MENU=$(D3_MENU),-T$(D3_SCRIPT),-Map,$(@:.elf=.map) $(D3_START) \
    $(filter %.c %.o,$(filter-out $(D3_START),$^)) \
    -Wl,--start-group $(D3_LDLIBS) $(D3_LIB) -lc -lgcc -Wl,--end-group -o $@

.PHONY: d3app d3-check-options usb console
d3app: $(D3_TARGET).3dox

# Keep the connection alive across builds. These targets never use standalone Execute.
usb console:
	$(MAKE) D3_DEBUG=1 d3app
	$(PYTHON) $(D3_PACK) $(if $(filter console,$@),console,reload) $(D3_TARGET).3dox

# A mode change must relink even if both libraries predate
# the last ELF. Retain the timestamp when the selected mode is unchanged.
D3_MODE = $(D3_DEBUG) $(D3_MENU) $(D3_ICON) $(D3_WIRELESS) $(D3_INDEXED_FONT) $(D3_SMALL_PAGES)
$(D3_TARGET).mode: d3-check-options
	mkdir -p $(@D)
	@printf '%s\n' '$(D3_MODE)' | cmp -s - $@ || printf '%s\n' '$(D3_MODE)' >$@

$(D3_TARGET).elf: $(D3_SOURCES) $(D3_HEADERS) $(D3_FILES) $(D3_TARGET).mode Makefile
	mkdir -p $(@D)
	$(D3_LINK)

$(D3_TARGET).bin: $(D3_TARGET).elf
	$(CROSS)objcopy -O binary $< $@

$(D3_TARGET).3dox: $(D3_TARGET).bin $(D3_TARGET).elf $(D3_PACK) $(D3_ICON) $(foreach r,$(D3_RESOURCES),$(lastword $(subst =, ,$(r))))
	$(PYTHON) $(D3_PACK) pack $< $@ --bss-from-elf $(D3_TARGET).elf $(if $(D3_ICON),--icon $(D3_ICON)) $(addprefix --resource ,$(D3_RESOURCES))

# Only the selected app loads the wireless build rules. The default SDK
# works without wireless sources, dependencies or a radio toolchain.
ifeq ($(D3_WIRELESS),wifi)
D3_WIRELESS_ROOT ?= $(D3_SDK)/wireless
D3_WIFI_DEPS ?= $(abspath $(D3_SDK)/../../refs/research)
# A custom adapter or transport selects a source build.
ifeq ($(origin D3_WIFI_ADAPTER),undefined)
ifeq ($(strip $(D3_WIFI_SOURCES)),)
D3_WIFI_LIB ?= $(wildcard $(D3_SDK)/lib/libd3wifi.a)
ifeq ($(strip $(D3_WIFI_LIB)),)
D3_WIFI_ADAPTER ?= $(wildcard $(abspath $(D3_SDK)/../../refs/wireless/libd3wifi.a))
endif
endif
endif
HOSTAP ?= $(D3_WIFI_DEPS)/wpa_supplicant-2.12.2
WOLF ?= $(D3_WIFI_DEPS)/wolfssl
include $(D3_WIRELESS_ROOT)/wireless.mk
ifeq ($(D3_DEBUG),1)
# The SDK wrapper references the radio archive again inside the link group.
$(D3_TARGET).elf: override D3_LDLIBS += -Wl,--wrap=d3_net_poll
endif
else ifneq ($(D3_WIRELESS),none)
$(error D3_WIRELESS must be none or wifi)
endif
