// SPDX-License-Identifier: GPL-3.0-only
// The native process runs the local DHCP/DNS/TCP peer. All station, AP
// authentication, frame protection and TCP client code executes on ARM11.
#include "ap.h"
#include "d3_tcp.h"
#include "netif.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

extern int system_call(int nr, int fd, void *p, unsigned n);
enum { PEER=3 };
static uint32_t epoch;
static bool unplugged;

// The Linux test process has a single foreground thread.
void __d3_core0(void) {}

uint32_t wifi_net_millis(void)
{
    struct { int32_t sec,nsec; } now;
    assert(!system_call(263,1,&now,0)); // Linux ARM clock_gettime(CLOCK_MONOTONIC)
    return (uint32_t)now.sec*1000u+now.nsec/1000000-epoch;
}

static int from_peer(uint8_t *buf, size_t max)
{
    if (unplugged) return -1;
    uint8_t request=0;
    assert(system_call(4,PEER,&request,1)==1);
    int n=system_call(3,PEER,buf,max);
    assert(n==1 || (n>=14 && (size_t)n<=max));
    return n==1 ? 0 : n;
}

static int to_peer(const uint8_t *buf, size_t n)
{
    return system_call(4,PEER,(void *)buf,n);
}

#include "client.h"

int main(void)
{
    uint16_t start[2];
    assert(system_call(3,PEER,start,sizeof(start))==sizeof(start));
    client_test(start[0],start[1]);
    fflush(stdout);
    return 0;
}
