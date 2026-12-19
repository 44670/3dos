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

# Some cross toolchains put a minimal Python ahead of the system interpreter.
ART_PYTHON ?= $(or $(shell $(PYTHON) -c 'import importlib.util as m, sys; \
    print(sys.executable if m.find_spec("scipy") else "")'),$(wildcard /usr/bin/python3),$(PYTHON))

# The shader and packed geometry are private to the game.
build/wake.shbin: wake.v.pica
	mkdir -p build
	$(PICASSO) -o $@ $<

build/sky.z build/emission.z build/glass.z build/spray.z build/crystal.z build/aurora.z build/trench.z build/breaker.z &: art/tex.py
	mkdir -p build
	"$(ART_PYTHON)" -B $<

build/world.z build/path.h build/meshes.h &: $(filter-out art/tex.py,$(wildcard art/*.py))
	mkdir -p build
	$(PYTHON) -B art/scene.py

build/assets.o: assets.S build/world.z build/sky.z build/emission.z build/glass.z build/spray.z build/crystal.z build/aurora.z build/trench.z build/breaker.z build/wake.shbin
	$(CROSS)gcc $(D3_FLAGS) -c $< -o $@

$(D3_TARGET).elf: build/assets.o build/path.h build/meshes.h

.PHONY: check
check: build/drive-test
	./$<

build/drive-test: tests/drive.c drive.h surge.h sound.h build/path.h
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -I. -Ibuild $< -lm -o $@
