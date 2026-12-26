// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { WIFI_MPDU = 1600, WIFI_ETHERNET = 1514 };
enum WifiMode { WIFI_PERSONAL_2 = 2, WIFI_PERSONAL_3 = 3 };
enum WifiStage { WIFI_OFF, WIFI_WAIT_AP, WIFI_AUTH, WIFI_SAE_CONFIRM, WIFI_ASSOC,
                 WIFI_EAPOL, WIFI_ONLINE, WIFI_FAILED };
typedef struct {
    uint8_t ssid[32], pass[64], ssid_len, pass_len, channel, mode;
} WifiProfile;

typedef struct {
    // A successful send consumes a complete MPDU excluding FCS. No reentry.
    int (*send)(const uint8_t *mpdu, size_t len);
    int (*select)(const uint8_t bssid[6], uint16_t aid);
} WifiRadio;

bool wifi_join(const WifiProfile *, const uint8_t mac[6], const WifiRadio *);
void wifi_leave(void);
enum WifiStage wifi_stage(void);
bool wifi_step(void);
int wifi_receive(const uint8_t *mpdu, size_t len, uint8_t ethernet[WIFI_ETHERNET]);
int wifi_transmit(const uint8_t *ethernet, size_t len);
