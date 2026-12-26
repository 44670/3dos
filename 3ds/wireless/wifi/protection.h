// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// One receive counter per TID and a separate management counter.
typedef struct {
    uint8_t key[16];
    bool live;
    uint64_t tx, rx[17];
} WifiKey;

bool wifi_key_set(WifiKey *, const uint8_t *key, size_t bytes, const uint8_t *rsc, size_t len);
int wifi_protect(WifiKey *, unsigned idx, uint8_t *mpdu, const uint8_t *body, size_t len);
int wifi_unprotect(WifiKey *, unsigned idx, const uint8_t *mpdu, size_t bytes, uint8_t *out);
bool wifi_group_management(WifiKey igtk[2], const uint8_t *mpdu, size_t bytes);
