# SPDX-License-Identifier: MIT OR GPL-3.0-only
.DEFAULT_GOAL := core

.PHONY: core
core:
	cargo build --release --offline --locked

ifneq ($(filter-out core,$(MAKECMDGOALS)),)
include 3ds/targets.mk
endif
