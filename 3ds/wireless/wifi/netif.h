// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Internal port. Only start after link authentication. Poll on the foreground
 * thread while idle, including after close so the FIN exchange can finish. */
int32_t wifi_net_poll(void); /* 0 acquiring, 1 has an IPv4 lease, negative on loss */
/* Read the last observed link state without polling or starting DHCP. */
int32_t wifi_net_status(void);
void wifi_net_stop(void);

/* The driver provides a wrapping millisecond clock and Ethernet II frames.
 * Receive returns zero on an empty queue. Any negative result ends the link.
 * A successful send consumes the complete frame synchronously. */
uint32_t wifi_net_millis(void);
int32_t wifi_net_read(uint8_t *frame, size_t capacity);
int32_t wifi_net_write(const uint8_t *frame, size_t len);

/* Bind callbacks after link startup. An optional tx_ready returns positive
 * when one frame can be accepted, zero when busy or negative on link loss.
 * RX may require a reply, so the stack also defers reads while TX is busy.
 * The readiness callback must make progress independently of reads. */
int32_t wifi_net_attach(const uint8_t mac[6], uint64_t seed,
                        uint32_t (*millis)(void), int32_t (*read_frame)(uint8_t *,size_t),
                        int32_t (*write_frame)(const uint8_t *,size_t), int32_t (*tx_ready)(void));
static inline int32_t wifi_net_start(const uint8_t mac[6], uint64_t seed)
{
    return wifi_net_attach(mac,seed,wifi_net_millis,wifi_net_read,wifi_net_write,NULL);
}

#ifdef __cplusplus
}
#endif
