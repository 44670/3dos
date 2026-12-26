# SPDX-License-Identifier: GPL-3.0-only
# Include after the SDK's 3dos.mk. The selection belongs to this application.
ifndef D3_TARGET
$(error Include the SDK 3dos.mk before wireless.mk)
endif
D3_WIRELESS ?= none
D3_WIRELESS_MK := $(lastword $(MAKEFILE_LIST))
D3_WIRELESS_DIR := $(abspath $(dir $(D3_WIRELESS_MK)))
D3_WIRELESS_CONFIG := $(D3_WIRELESS)

# Re-link when the mode changes, even if the two sets of libraries predate
# the current application. Preserve the timestamp on an unchanged build.
$(D3_TARGET).wireless: d3-check-options
	@mkdir -p $(@D)
	@printf '%s\n' '$(D3_WIRELESS_CONFIG)' | cmp -s - $@ || printf '%s\n' '$(D3_WIRELESS_CONFIG)' >$@
$(D3_TARGET).elf: $(D3_WIRELESS_MK) $(D3_TARGET).wireless

ifeq ($(D3_WIRELESS),wifi)
DEVKITPRO ?= /opt/devkitpro
D3_WIFI_BUILD ?= $(D3_OUT)/$(D3_APP)-wifi
D3_WIFI_DIR := $(D3_WIRELESS_DIR)/wifi
D3_WIRELESS_CONFIG += $(D3_WIFI_DIR) $(D3_WIFI_BUILD) $(D3_WIFI_SOURCES) $(D3_WIFI_ADAPTER) $(D3_DEBUG)
$(D3_TARGET).elf: override D3_CFLAGS += -DD3_WIRELESS_WIFI=1 -I$(D3_WIFI_DIR)
D3_WIRELESS_CONFIG += $(D3_WIFI_LIB)
ifneq ($(strip $(D3_WIFI_LIB)),)
$(D3_TARGET).elf: $(D3_WIFI_LIB) $(wildcard $(D3_WIFI_DIR)/d3_*.h)
$(D3_TARGET).elf: override D3_LDLIBS += $(D3_WIFI_LIB) -lm
else
D3_WIFI_LIBS := $(D3_WIFI_BUILD)/libstation.a \
    $(D3_WIFI_BUILD)/net/armv6-none-eabihf/release/libd3_tcp.a \
    $(D3_WIFI_BUILD)/wolf-arm/src/.libs/libwolfssl.a $(if $(MBEDTLS),$(D3_WIFI_BUILD)/libmbedcrypto.a)
# A status query or a custom Ethernet driver must not pull in the board
# adapter. Let the linker extract the saved-session code only for its users.
D3_WIFI_API := $(D3_TARGET).wifi.a
D3_WIFI_HEADERS := $(wildcard $(D3_WIFI_DIR)/*.h $(D3_WIFI_DIR)/setup/*.h)
ifneq ($(strip $(D3_WIFI_ADAPTER)),)
D3_WIFI_PROFILE_FLAGS := -DD3_WIFI_HAS_ADAPTER=1 -I$(D3_SDK)/wireless
D3_WIFI_HEADERS += $(D3_SDK)/wireless/radio.h
$(D3_TARGET).elf: $(D3_WIFI_ADAPTER)
endif
$(D3_WIFI_API): $(D3_WIFI_DIR)/saved.c $(D3_WIFI_HEADERS) $(D3_INCLUDES) $(D3_WIRELESS_MK) $(D3_TARGET).wireless
	$(CROSS)gcc $(D3_FLAGS) $(D3_WIFI_PROFILE_FLAGS) -c $< -o $@.o
	$(CROSS)ar rcsD $@ $@.o
$(D3_TARGET).elf: override D3_LDLIBS += -Wl,--start-group $(D3_WIFI_API) $(filter %.a,$(D3_WIFI_ADAPTER)) $(D3_WIFI_LIBS) \
    $(if $(MBEDTLS),,-L$(DEVKITPRO)/portlibs/3ds/lib -lmbedcrypto) -lm -Wl,--end-group

# Run the port rules in a separate make context so their flags, targets and
# default goal never replace an application's own rules.
.PHONY: d3-wifi-libs
d3-wifi-libs:
	$(MAKE) -f $(D3_WIFI_DIR)/port.mk OUT="$(D3_WIFI_BUILD)" CROSS="$(CROSS)" DEVKITPRO="$(DEVKITPRO)" \
	    $(if $(HOSTAP),HOSTAP="$(HOSTAP)") $(if $(WOLF),WOLF="$(WOLF)") $(if $(MBEDTLS),MBEDTLS="$(MBEDTLS)") arm
$(D3_WIFI_LIBS): d3-wifi-libs
	@test -s "$@"
$(D3_TARGET).elf: $(D3_WIFI_LIBS) $(D3_WIFI_API) $(D3_WIFI_HEADERS) \
    $(D3_WIFI_DIR)/status.c $(D3_WIFI_SOURCES)
endif
else ifneq ($(D3_WIRELESS),none)
$(error D3_WIRELESS must be none or wifi)
endif
