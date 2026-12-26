// SPDX-License-Identifier: GPL-3.0-only
// Single-threaded supplicant port. The launcher provides a fresh OS seed for
// every boot. There is no clock, MAC or password fallback for entropy.
#include "includes.h"
#include "common.h"
#include <mbedtls/constant_time.h>
#include <mbedtls/hmac_drbg.h>
#include "entropy.h"
#include "seed.h"
#include "../netif.h"

static mbedtls_hmac_drbg_context rng;
static bool seeded;

void wifi_entropy_end(void)
{
    mbedtls_hmac_drbg_free(&rng);
    seeded = false;
}

int wifi_entropy_begin(uint8_t seed[64])
{
    wifi_entropy_end();
    uint8_t any = 0;
    for (unsigned i=0;i<64;++i) any |= seed[i];
    mbedtls_hmac_drbg_init(&rng);
    const mbedtls_md_info_t *hash = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    seeded = any && hash && !mbedtls_hmac_drbg_seed_buf(&rng,hash,seed,64);
    forced_memzero(seed,64);
    if (!seeded) wifi_entropy_end();
    return seeded ? 0 : -1;
}

int os_get_random(unsigned char *out,size_t n)
{
    return seeded && !mbedtls_hmac_drbg_random(&rng,out,n) ? 0 : -1;
}

int d3_wpa_seed(unsigned char *out,unsigned n) { return os_get_random(out,n); }
int os_memcmp_const(const void *a,const void *b,size_t n) { return mbedtls_ct_memcmp(a,b,n); }
void *os_zalloc(size_t n) { return calloc(1,n); }
void *os_memdup(const void *src,size_t n)
{
    void *out = malloc(n);
    if (out && src) memcpy(out,src,n);
    return out;
}

int os_get_reltime(struct os_reltime *t)
{
    static uint32_t last;
    static uint64_t elapsed;
    uint32_t now=wifi_net_millis();
    elapsed += (uint32_t)(now-last);
    last=now;
    t->sec=elapsed/1000;
    t->usec=elapsed%1000*1000;
    return 0;
}

// Only the test authenticator uses this timestamp. No wall clock is assumed.
int os_get_time(struct os_time *t)
{
    struct os_reltime now;
    os_get_reltime(&now);
    t->sec=now.sec;
    t->usec=now.usec;
    return 0;
}

unsigned long os_random(void)
{
    unsigned long value;
    if (os_get_random((unsigned char *)&value,sizeof(value))) abort();
    return value;
}
