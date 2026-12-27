# SPDX-License-Identifier: GPL-3.0-only
# The wireless kit and the development tree use the same relative build rules.
.DEFAULT_GOAL := check
WIFI := $(patsubst %/,%,$(dir $(lastword $(MAKEFILE_LIST))))
OUT ?= build/wifi
HOSTAP ?= refs/research/wpa_supplicant-2.12.2
WOLF ?= refs/research/wolfssl
DEVKITPRO ?= /opt/devkitpro
CROSS ?= $(DEVKITPRO)/devkitARM/bin/arm-none-eabi-
NIGHTLY ?= nightly
TARGET := armv6-none-eabihf
NET := $(abspath $(OUT))/net
MANIFEST := $(WIFI)/Cargo.toml
CARGO_IN := $(MANIFEST) $(WIFI)/Cargo.lock $(WIFI)/port.mk $(wildcard $(WIFI)/src/*.rs)
RUST_ENV := CARGO_TARGET_DIR=$(NET)
RUST_FLAGS = -Ctarget-cpu=mpcore -Cpanic=abort -Cdebuginfo=0 --remap-path-prefix=$(CURDIR)=. --remap-path-prefix=$(or $(CARGO_HOME),$(HOME)/.cargo)=/cargo
RUST_FLAGS += --remap-path-prefix=$(abspath $(WIFI))=/wifi --remap-path-prefix=$(shell rustc +$(NIGHTLY) --print sysroot)=/rust
NATIVE_NET := $(NET)/release/libd3_tcp.a
ARM_NET := $(NET)/$(TARGET)/release/libd3_tcp.a
$(NATIVE_NET): $(CARGO_IN)
	$(RUST_ENV) cargo build --manifest-path $(MANIFEST) --release --locked
$(ARM_NET): $(CARGO_IN)
	$(RUST_ENV) RUSTFLAGS="$(RUST_FLAGS)" cargo +$(NIGHTLY) build --manifest-path $(MANIFEST) --release --locked \
	  -Zbuild-std=core -Zbuild-std-features=compiler-builtins-mem --target $(TARGET)

ARCH := -mcpu=mpcore -marm -mfpu=vfp -mfloat-abi=hard -mtp=soft -mno-unaligned-access
WBUILD := $(abspath $(OUT))/wolf-arm
WOLFLIB := $(WBUILD)/src/.libs/libwolfssl.a
WFLAGS := $(ARCH) -Os -ffunction-sections -fdata-sections -DNO_WRITEV -DNO_DEV_RANDOM \
    -DCUSTOM_RAND_GENERATE_SEED=d3_wpa_seed -include $(abspath $(WIFI))/port/seed.h \
    -DWOLFSSL_USER_IO -DWOLFSSL_NO_SOCK -DNO_WOLFSSL_DIR
$(WOLFLIB): $(WIFI)/port/seed.h $(WOLF)/configure $(WIFI)/port.mk
	mkdir -p $(WBUILD)
	cd $(WBUILD) && PATH="$(dir $(CROSS)):$$PATH" CFLAGS="$(WFLAGS)" LDFLAGS=-specs=nosys.specs \
	    $(abspath $(WOLF))/configure --host=arm-none-eabi --disable-shared --enable-static \
	    --enable-singlethreaded --enable-wpas --enable-cryptonly --disable-examples --disable-crypttests \
	    --disable-filesystem --disable-asm --disable-errorstrings --disable-arc4
	PATH="$(dir $(CROSS)):$$PATH" $(MAKE) -C $(WBUILD)
$(WOLF)/configure:
	cd $(WOLF) && bash autogen.sh

WARN := -Wall -Wextra -Werror
BASE := -std=gnu11 -Os -g -ffile-prefix-map=$(abspath $(HOSTAP))=/wpa -ffile-prefix-map=$(abspath $(WIFI))=/wifi -ffunction-sections -fdata-sections -I$(WIFI)
WP := $(HOSTAP)/src
WPA_FLAGS := -isystem $(WP) -isystem $(WP)/utils -DCONFIG_SAE -DCONFIG_SHA256 -DCONFIG_ECC \
    -DCONFIG_NO_RANDOM_POOL -DCONFIG_NO_RC4 -DCONFIG_NO_TKIP -DCONFIG_NO_VLAN \
    -DCONFIG_NO_RADIUS -DCONFIG_NO_STDOUT_DEBUG -DCONFIG_NO_WPA_MSG -DCONFIG_NO_HOSTAPD_LOGGER
WPA_COMMON := utils/common utils/wpabuf common/ieee802_11_common common/wpa_common \
    common/sae common/dragonfly crypto/dh_groups crypto/sha1-prf crypto/sha256-prf crypto/sha256-kdf \
    crypto/aes-ccm crypto/aes-siv crypto/aes-ctr rsn_supp/wpa rsn_supp/wpa_ie rsn_supp/pmksa_cache
WPA_PC := $(WPA_COMMON) utils/os_unix crypto/crypto_openssl ap/wpa_auth ap/wpa_auth_ie ap/pmksa_cache_auth
WPA_ARM := $(WPA_COMMON) crypto/crypto_wolfssl
WPA_PC_OBJS := $(addprefix $(OUT)/pc/,$(addsuffix .o,$(WPA_PC)))
WPA_ARM_OBJS := $(addprefix $(OUT)/arm/,$(addsuffix .o,$(WPA_ARM)))
ARM_FLAGS := $(ARCH) -I$(WIFI)/port -I$(DEVKITPRO)/libctru/include -include $(WIFI)/port/target.h \
    -I$(WBUILD) -I$(WOLF) -DWOLFSSL_DER_LOAD
$(OUT)/pc/%.o: $(WP)/%.c $(WIFI)/port.mk
	@mkdir -p $(@D)
	$(CC) $(BASE) $(WPA_FLAGS) -Wno-deprecated-declarations -MMD -MP -c $< -o $@
$(OUT)/arm/%.o: $(WP)/%.c $(WIFI)/port.mk $(WOLFLIB)
	@mkdir -p $(@D)
	$(CROSS)gcc $(BASE) $(WPA_FLAGS) $(ARM_FLAGS) -MMD -MP -c $< -o $@
-include $(WPA_PC_OBJS:.o=.d) $(WPA_ARM_OBJS:.o=.d)

.PHONY: check check-tcp
check: check-rsn check-tcp
SLIRP_CFLAGS ?= $(shell pkg-config --cflags slirp 2>/dev/null || echo -I$(OUT)/slirp/usr/include)
SLIRP_LIBS ?= $(shell pkg-config --libs slirp 2>/dev/null || echo -l:libslirp.so.0)
STATION := $(addprefix $(WIFI)/,security.c protection.c station.c timers.c)
SUPP_WARN := $(WARN) -Wno-unused-parameter
$(OUT)/arm/%.o: $(WIFI)/%.c $(WIFI)/port.mk
	@mkdir -p $(@D)
	$(CROSS)gcc $(BASE) $(WPA_FLAGS) $(ARM_FLAGS) $(SUPP_WARN) -MMD -MP -c $< -o $@
$(OUT)/pc/%.o: $(WIFI)/%.c $(WIFI)/port.mk
	@mkdir -p $(@D)
	$(CC) $(BASE) $(WPA_FLAGS) $(SUPP_WARN) -MMD -MP -c $< -o $@
PC_STA := $(patsubst $(WIFI)/%.c,$(OUT)/pc/%.o,$(STATION))
ARM_STA := $(patsubst $(WIFI)/%.c,$(OUT)/arm/%.o,$(STATION))
-include $(PC_STA:.o=.d) $(ARM_STA:.o=.d) $(OUT)/pc/tests/ap.d
.PHONY: check-rsn
check-rsn: $(OUT)/test-rsn
	$<
$(OUT)/test-rsn: $(WIFI)/tests/rsn.c $(WIFI)/tests/ap.h $(OUT)/pc/tests/ap.o $(PC_STA) $(WPA_PC_OBJS)
	$(CC) $(BASE) $(WARN) -Wl,--gc-sections $(filter %.c %.o,$^) -lcrypto -o $@

check-tcp: $(OUT)/test-tcp
	$< 2
	$< 3
NET_HEADERS := $(addprefix $(WIFI)/,d3_net.h d3_tcp.h d3_udp.h netif.h tests/client.h tests/datagram.h)
$(OUT)/test-tcp: $(WIFI)/tests/tcp.c $(OUT)/pc/tests/ap.o $(PC_STA) $(WPA_PC_OBJS) $(NATIVE_NET) $(NET_HEADERS)
	$(CC) $(BASE) $(WARN) $(SLIRP_CFLAGS) -Wl,--gc-sections $(filter %.c %.o %.a,$^) -lcrypto $(SLIRP_LIBS) -lpthread -ldl -lm -o $@

PORTLIBS := $(DEVKITPRO)/portlibs/3ds
# A release can build just the required mbedTLS modules from pinned sources.
# Other source builds use the devkitPro port as before.
ifneq ($(strip $(MBEDTLS)),)
MBED_FLAGS := -I$(MBEDTLS)/include -DMBEDTLS_CONFIG_FILE='"mbed_config.h"'
MBED_OBJECTS := $(addprefix $(OUT)/mbed/,constant_time.o hmac_drbg.o md.o platform_util.o sha256.o)
$(OUT)/mbed/%.o: $(MBEDTLS)/library/%.c $(WIFI)/port/mbed_config.h $(WIFI)/port.mk
	@mkdir -p $(@D)
	$(CROSS)gcc $(ARCH) -Os -ffunction-sections -fdata-sections -I$(WIFI)/port $(MBED_FLAGS) -c $< -o $@
$(OUT)/libmbedcrypto.a: $(MBED_OBJECTS)
	$(CROSS)ar rcsD $@ $^
$(OUT)/arm/port/os.o: ARM_FLAGS += $(MBED_FLAGS)
$(OUT)/arm/port/os.o: $(WIFI)/port/mbed_config.h
arm $(OUT)/test-rsn-arm $(OUT)/test-tcp-arm: $(OUT)/libmbedcrypto.a
else
$(OUT)/arm/port/os.o: ARM_FLAGS += -I$(PORTLIBS)/include
endif
ARM_AUTH := $(ARM_STA) $(OUT)/arm/port/os.o $(WPA_ARM_OBJS)
ARM_AP := $(OUT)/arm/tests/ap.o $(addprefix $(OUT)/arm/ap/,wpa_auth.o wpa_auth_ie.o pmksa_cache_auth.o)
ARM_STATION := $(OUT)/libstation.a
.PHONY: arm
arm: $(ARM_STATION) $(ARM_NET) $(WOLFLIB)
$(ARM_STATION): $(ARM_AUTH)
	$(CROSS)ar rcs $@ $^
ARM_LIBS := $(WOLFLIB) $(if $(MBEDTLS),$(OUT)/libmbedcrypto.a,-L$(PORTLIBS)/lib -lmbedcrypto) -lm
.PHONY: check-arm
check-arm: $(OUT)/test-rsn-arm
	qemu-arm -cpu arm11mpcore $<
$(OUT)/test-rsn-arm: $(WIFI)/tests/entry.S $(WIFI)/tests/arm.c $(WIFI)/tests/rsn.c $(WIFI)/tests/ap.h $(ARM_AP) $(ARM_AUTH) $(WOLFLIB)
	$(CROSS)gcc $(ARCH) $(BASE) $(WARN) -nostartfiles -Wl,-e,_start,--gc-sections,-z,noexecstack \
	    $(filter %.c %.o %.S,$^) -Wl,--start-group $(ARM_LIBS) -lc -lgcc -lnosys -Wl,--end-group -o $@

-include $(ARM_AP:.o=.d) $(OUT)/arm/port/os.d
$(OUT)/test-tcp: $(WIFI)/tests/client.h $(WIFI)/tests/ap.h
.PHONY: check-arm-tcp
check-arm-tcp: $(OUT)/test-tcp $(OUT)/test-tcp-arm
	$< 2 $(OUT)/test-tcp-arm
	$< 3 $(OUT)/test-tcp-arm
$(OUT)/test-tcp-arm: $(addprefix $(WIFI)/tests/,entry.S arm.c arm_tcp.c client.h ap.h) $(NET_HEADERS) $(ARM_AP) $(ARM_AUTH) $(ARM_NET) $(WOLFLIB)
	$(CROSS)gcc $(ARCH) $(BASE) $(WARN) -nostartfiles -Wl,-e,_start,--gc-sections,-z,noexecstack \
	    $(filter %.c %.o %.S,$^) -Wl,--start-group $(ARM_NET) $(ARM_LIBS) -lc -lgcc -lnosys -Wl,--end-group -o $@
