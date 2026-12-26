# SPDX-License-Identifier: GPL-3.0-only
# Separate settings process launched by Menu from /3dos/__sys/wifi.3dox.
D3_SDK ?= ../../../../build/sdk
D3_APP := wifi
D3_WIRELESS := wifi
D3_WIFI_ADAPTER :=
D3_WIFI_LIB :=
D3_WIFI_SETTINGS_ADAPTER ?= $(abspath $(D3_SDK)/../../3ds/wireless/ar6014/build/libd3wifi-settings.a)
D3_SOURCES := $(D3_SDK)/wireless/wifi/setup/main.c
D3_CFLAGS := -Werror
D3_WIFI_SOURCES := $(D3_WIFI_SETTINGS_ADAPTER)
D3_LDLIBS := $(filter %.a,$(D3_WIFI_SETTINGS_ADAPTER))
include $(D3_SDK)/3dos.mk
