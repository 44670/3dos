// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { WIFI_MPDU = 1600, WIFI_ETHERNET = 1514 };
enum WifiMode { WIFI_PERSONAL_2 = 2, WIFI_PERSONAL_3 = 3 };
enum { WIFI_OFFER_PSK = 1, WIFI_OFFER_SAE = 2 };
typedef struct {
    uint8_t ssid[32], ssid_len, channel, modes;
} WifiNetwork;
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

// Parse one FCS-checked beacon without starting an association.
bool wifi_scan_beacon(const uint8_t *frame, size_t len, uint8_t channel, WifiNetwork *network);
bool wifi_join(const WifiProfile *, const uint8_t mac[6], const WifiRadio *);
// Notify the current AP before normal shutdown, while the session keys exist.
bool wifi_notify_leave(void);
void wifi_leave(void);
enum WifiStage wifi_stage(void);
bool wifi_step(void);
int wifi_receive(const uint8_t *mpdu, size_t len, uint8_t ethernet[WIFI_ETHERNET]);
int wifi_transmit(const uint8_t *ethernet, size_t len);
// Borrow the associated AP's rate set until the next station operation.
unsigned wifi_station_rates(const uint8_t **rates_out);
