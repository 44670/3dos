// SPDX-License-Identifier: GPL-3.0-only
// Only the supplicant's timer interface is needed on a polled radio.
#include "includes.h"
#include "common.h"
#include "eloop.h"
#include "security.h"
#include "netif.h"

typedef struct {
    eloop_timeout_handler fn;
    void *ctx, *user;
    uint64_t at;
} Alarm;
static Alarm jobs[24];

static uint64_t now(void)
{
    static uint32_t last;
    static uint64_t ms;
    uint32_t tick=wifi_net_millis();
    ms+=(uint32_t)(tick-last);
    last=tick;
    return ms*1000;
}

int eloop_register_timeout(unsigned sec, unsigned us, eloop_timeout_handler fn, void *ctx, void *user)
{
    for (unsigned i=0; i<ARRAY_SIZE(jobs); ++i) if (!jobs[i].fn) {
        jobs[i] = (Alarm){fn,ctx,user,now()+(uint64_t)sec*1000000+us};
        return 0;
    }
    return -1;
}

int eloop_cancel_timeout(eloop_timeout_handler fn, void *ctx, void *user)
{
    int count=0;
    for (unsigned i=0; i<ARRAY_SIZE(jobs); ++i) {
        Alarm *j = &jobs[i];
        if (j->fn != fn || (ctx!=ELOOP_ALL_CTX && ctx!=j->ctx) ||
            (user!=ELOOP_ALL_CTX && user!=j->user)) continue;
        *j=(Alarm){0};
        ++count;
    }
    return count;
}

int eloop_deplete_timeout(unsigned sec, unsigned us, eloop_timeout_handler fn, void *ctx, void *user)
{
    uint64_t time = now()+(uint64_t)sec*1000000+us;
    for (unsigned i=0; i<ARRAY_SIZE(jobs); ++i) {
        Alarm *j = &jobs[i];
        if (j->fn != fn || ctx!=j->ctx || user!=j->user) continue;
        if (j->at <= time) return 0;
        j->at = time;
        return 1;
    }
    return -1;
}

void wifi_timers(void)
{
    for (unsigned budget=0; budget<ARRAY_SIZE(jobs); ++budget) {
        Alarm *first = NULL;
        uint64_t time = now();
        for (unsigned i=0; i<ARRAY_SIZE(jobs); ++i)
            if (jobs[i].fn && jobs[i].at<=time && (!first || jobs[i].at < first->at)) first=&jobs[i];
        if (!first) break;
        Alarm run = *first;
        *first = (Alarm){0};
        run.fn(run.ctx,run.user);
    }
}
