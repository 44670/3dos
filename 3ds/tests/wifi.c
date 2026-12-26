// SPDX-License-Identifier: GPL-3.0-only
// Compile the same application with and without the optional SDK module.
#include <stdio.h>
#ifdef D3_WIRELESS_WIFI
#include <3dos.h>
#include "wireless/radio.h"
#include "d3_tcp.h"
#include "d3_udp.h"
#include "d3_wifi.h"
#include "netif.h"
#include "station.h"

static unsigned writes;
static volatile unsigned stops;

static void stop_link(void)
{
    wifi_net_stop();
    ++stops;
}
uint32_t wifi_net_millis(void) { return 1; }
int32_t wifi_net_read(uint8_t *data, size_t len)
{
    (void)data;
    (void)len;
    return 0;
}
int32_t wifi_net_write(const uint8_t *data, size_t len)
{
    if (len < 14 || data[12] != 8 || data[13] != 0) return -1;
    ++writes;
    return (int32_t)len;
}

static int check_link(void)
{
    const uint8_t mac[6] = {2, 0, 0, 0, 0, 1};
    if (wifi_stage() != WIFI_OFF || d3_3ds_wifi_status() != D3_WIFI_OFF ||
        d3_net_poll(NULL, 0, 0) != D3_TCP_OFFLINE)
        return 1;
    // Synthetic link without a DHCP server. No radio access.
    if (wifi_net_start(mac, 1234)) return 2;
    uint32_t ip;
    uint16_t local;
    if (d3_3ds_wifi_status() != D3_WIFI_CONNECTING ||
        d3_dns_resolve_ipv4("192.0.2.1", &ip, 1, 10) != 1 ||
        ((uint8_t *)&ip)[0] != 192 || ((uint8_t *)&ip)[3] != 1) return 8;
    if (d3_tcp_connect_async("::1", 80) != D3_TCP_INVALID) return 3;
    d3_pollfd p = {.fd = d3_tcp_connect_async("192.0.2.1", 80), .events = D3_POLLOUT};
    if (p.fd <= 0 || writes) return 4;
    if (d3_tcp_getsockname(p.fd, &ip, &local) != D3_TCP_AGAIN || writes) return 9;
    int udp = d3_udp_open(0);
    if (udp <= 0 || udp == p.fd || d3_udp_getsockname(udp, &ip, &local) != D3_NET_AGAIN) return 12;
    d3_pollfd both[] = {p, {udp, D3_POLLIN | D3_POLLOUT, 1, 1}};
    if (d3_net_poll(both, 2, 0) || both[0].revents || both[0].error ||
        both[1].revents || both[1].error || !writes) return 5;
    if (d3_udp_sendto(udp, "x", 1, ip, 3737, 0) != D3_NET_AGAIN ||
        d3_udp_recvfrom(udp, NULL, 0, NULL, NULL, 0) != D3_NET_AGAIN) return 13;
    if (d3_udp_close(udp) || d3_net_poll(both, 2, 0) != 1 ||
        both[1].revents != D3_POLLNVAL || both[1].error != D3_NET_INVALID) return 14;
    if (d3_tcp_send(p.fd, "x", 1, 0) != D3_TCP_AGAIN) return 6;
    if (d3_tcp_close(p.fd) || d3_net_poll(&p, 1, 0) != 1 ||
        p.revents != D3_POLLNVAL || p.error != D3_TCP_INVALID) return 7;
    return 0;
}
#endif

int main(void)
{
#ifdef D3_WIRELESS_WIFI
    if (d3_3ds_radio_claim(NULL)==0 || d3_3ds_radio_claim(stop_link) ||
        d3_3ds_radio_claim(stop_link)==0) return 10;
    int rc = check_link();
    d3_3ds_radio_release();
    d3_3ds_radio_release();
    if (stops!=1 || d3_3ds_radio_claim(stop_link)) return 11;
    if (rc) {
        printf("Network failed at step %d\n", rc);
        return rc;
    }
    puts("TCP and UDP poll passed");
    // A missing menu leaves us running. A valid one takes over directly.
    if (d3_return_to_menu(0,NULL)>=0 || stops!=1) return 12;
    puts("Failed handoff kept the session");
#else
    puts("Wireless disabled");
#endif
    return 0;
}
