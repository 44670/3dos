# SPDX-License-Identifier: GPL-3.0-only
D3_SDK ?= ../../../build/sdk
D3_APP := race
D3_DEBUG ?= 1
D3_SOURCES := race.c
DEVKITPRO ?= /opt/devkitpro
CTR := $(DEVKITPRO)/libctru
PORT := $(DEVKITPRO)/portlibs/3ds
PICASSO ?= $(DEVKITPRO)/tools/bin/picasso
D3_CFLAGS := -O3 -Werror -fno-math-errno -I$(CTR)/include -I$(PORT)/include -Ibuild
D3_LDLIBS := -L$(CTR)/lib -L$(PORT)/lib -lcitro3d -lctru -lz -lm -Wl,--wrap=svcBreak
include $(D3_SDK)/3dos.mk

# The shader and packed geometry are private to the game.
build/wake.shbin: wake.v.pica
	mkdir -p build
	$(PICASSO) -o $@ $<

build/sky.z: art/tex.py
	mkdir -p build
	$(PYTHON) -B $<

build/world.z build/path.h build/meshes.h &: art/path.py art/course.py art/scene.py art/vehicle.py art/landmarks.py
	mkdir -p build
	$(PYTHON) -B art/scene.py

build/assets.o: assets.S build/world.z build/sky.z build/wake.shbin
	$(CROSS)gcc $(D3_FLAGS) -c $< -o $@

$(D3_TARGET).elf: build/assets.o build/path.h build/meshes.h
