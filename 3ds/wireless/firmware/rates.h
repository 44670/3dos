// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Linux v6.12 ath5k/ath5k.h, ATH5K_RATE_CODE_* for long CCK and ERP-OFDM.
// In ascending order for nearest-rate selection. Expand as comparisons on
// the radio CPU so its ROM-controlled literal base can stay unchanged.
#define WLAN_RATES(X) \
    X(2,  0x1a) \
    X(6,  0x0b) \
    X(9,  0x0f) \
    X(12, 0x0a) \
    X(18, 0x0e) \
    X(24, 0x09) \
    X(36, 0x0d) \
    X(48, 0x08) \
    X(54, 0x0c)
