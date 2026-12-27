# SPDX-License-Identifier: GPL-3.0-only
# ARM11 platform archives. The input is the complete checked Xtensa image.
D3_SDK ?= ../../../build/sdk
DEVKITARM ?= /opt/devkitpro/devkitARM
CROSS ?= $(DEVKITARM)/bin/arm-none-eabi-
OUT ?= build
IMAGE ?= ../firmware/build/wifi.bin
FLAGS := -mcpu=mpcore -marm -mfpu=vfp -mfloat-abi=hard -mtp=soft -mno-unaligned-access \
    -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -fno-unwind-tables \
    -fno-asynchronous-unwind-tables -std=c11 -O2 -Wall -Wextra -Werror \
    -I$(D3_SDK)/include -I.. -I../firmware -I../wifi
.PHONY: all
.DELETE_ON_ERROR:
all: $(OUT)/station-driver.a $(OUT)/libd3wifi-settings.a
$(OUT)/%.o: %.c Makefile
	mkdir -p $(@D)
	$(CROSS)gcc $(FLAGS) -MMD -MP -c $< -o $@
$(OUT)/image.o: image.S $(IMAGE) Makefile
	mkdir -p $(@D)
	$(CROSS)gcc $(FLAGS) -DWIFI_IMAGE='"$(IMAGE)"' -c $< -o $@
$(OUT)/station-driver.a: $(OUT)/saved.o $(OUT)/factory.o $(OUT)/image.o
	$(CROSS)ar rcsD $@ $^
$(OUT)/libd3wifi-settings.a: $(OUT)/settings.o $(OUT)/factory.o $(OUT)/image.o
	$(CROSS)ar rcsD $@ $^
-include $(OUT)/saved.d $(OUT)/factory.d $(OUT)/settings.d

# Build the single application library in the SD download. Keep the settings
# editor separate. Resolve internal dependencies now, then expose only the Wi-Fi
# API so applications can link their own TLS and Rust libraries.
DEVKITPRO ?= /opt/devkitpro
STACK ?= ../../../build/wifi
PORTLIBS := $(DEVKITPRO)/portlibs/3ds/lib
DEPS := $(STACK)/libstation.a $(STACK)/net/armv6-none-eabihf/release/libd3_tcp.a \
    $(STACK)/wolf-arm/src/.libs/libwolfssl.a $(if $(MBEDTLS),$(STACK)/libmbedcrypto.a,$(PORTLIBS)/libmbedcrypto.a)
API := d3_3ds_wifi_open_saved d3_3ds_wifi_close d3_3ds_wifi_status d3_3ds_wifi_set_tx_rate d3_3ds_wifi_random \
    d3_dns_resolve_ipv4 d3_dns_start_ipv4 d3_dns_poll_ipv4 d3_dns_cancel \
    d3_net_poll d3_tcp_connect d3_tcp_connect_async d3_tcp_send \
    d3_tcp_recv d3_tcp_getsockname d3_tcp_close d3_udp_open d3_udp_sendto \
    d3_udp_recvfrom d3_udp_getsockname d3_udp_close
.PHONY: prebuilt
prebuilt: $(OUT)/sd/libd3wifi.a
$(OUT)/profile.o: ../wifi/saved.c Makefile
	mkdir -p $(@D)
	$(CROSS)gcc $(FLAGS) -DD3_WIFI_HAS_ADAPTER=1 -MMD -MP -c $< -o $@
$(OUT)/status.o: ../wifi/status.c Makefile
	mkdir -p $(@D)
	$(CROSS)gcc $(FLAGS) -MMD -MP -c $< -o $@
-include $(OUT)/profile.d $(OUT)/status.d
$(OUT)/sd/wifi.o: $(OUT)/profile.o $(OUT)/status.o $(OUT)/station-driver.a $(DEPS)
	mkdir -p $(@D)
	$(CROSS)ld -r -z noexecstack --gc-sections --strip-debug $(addprefix -u ,$(API)) --start-group $^ --end-group -o $@.tmp
	$(CROSS)objcopy $(addprefix -G ,$(API)) $@.tmp $@
$(OUT)/sd/libd3wifi.a: $(OUT)/sd/wifi.o
	$(CROSS)ar rcsD $@ $<
