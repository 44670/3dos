// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "station.h"
#include "protection.h"

typedef struct {
    WifiKey pair, group[4], management[2];
    bool pmf, h2e, failed;
    int (*eapol)(const uint8_t *packet, size_t bytes);
} WifiSecurity;

// The project has one radio. Only one security association can own it.
unsigned wifi_rsn_modes(const uint8_t *rsn, const uint8_t *rsnxe);
bool wifi_rsn_open(WifiSecurity *, const WifiProfile *, const uint8_t *mac, const uint8_t *ap,
                   const uint8_t *rsn, const uint8_t *rsnxe);
void wifi_rsn_close(void);
int wifi_rsn_elements(uint8_t *out, size_t capacity);
void wifi_rsn_associated(void);
void wifi_rsn_eapol(const uint8_t *, size_t, bool encrypted);
bool wifi_rsn_ready(void);
int wifi_sae_start(const WifiProfile *, uint8_t *, size_t);
int wifi_sae_commit(const uint8_t *, size_t, uint8_t *, size_t);
bool wifi_sae_confirm(const uint8_t *, size_t);
void wifi_timers(void);
