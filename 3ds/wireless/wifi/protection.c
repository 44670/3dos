// SPDX-License-Identifier: GPL-3.0-only
// Three-address 802.11 CCMP-128 and BIP-CMAC-128 framing.
// Linux v6.12 net/mac80211/wpa.c is the reference for the field order below.
// Cryptographic operations use the supplicant's crypto provider.
#include "includes.h"
#include "common.h"
#include "crypto/aes_wrap.h"
#include "protection.h"

// Align both buffers for the provider's word accesses and reserve the final
// full AES block even when an SDU ends on a partial block.
typedef struct {
    _Alignas(4) uint8_t plain[(1508+15)&~15], cipher[(1508+15)&~15];
} CcmBlocks;

static uint64_t counter(const uint8_t p[6])
{
    uint64_t n = 0;
    for (int i = 5; i >= 0; --i) n = (n << 8) | p[i];
    return n;
}

bool wifi_key_set(WifiKey *k, const uint8_t *key, size_t bytes, const uint8_t *rsc, size_t len)
{
    if (!key || bytes != sizeof(k->key) || (len && (!rsc || len != 6))) return false;
    uint64_t floor = len ? counter(rsc) : 0;
    // A repeated install must never roll back either counter.
    if (!k->live || os_memcmp_const(k->key, key, bytes)) {
        forced_memzero(k, sizeof(*k));
        memcpy(k->key, key, bytes);
        k->live = true;
    }
    for (unsigned i = 0; i < 17; ++i) if (k->rx[i] < floor) k->rx[i] = floor;
    return true;
}

// Compare ccmp_gcmp_aad and ccmp_special_blocks. The supplicant takes the
// AAD length separately and expects just the 13 nonce bytes from block B0.
static unsigned blocks(const uint8_t *f, uint8_t aad[24], uint8_t nonce[13], uint64_t pn)
{
    bool mgmt = !(f[0] & 12), qos = f[0] == 0x88;
    aad[0] = mgmt ? f[0] : f[0] & 0x8f;
    aad[1] = f[1] & (qos ? 0x47 : 0xc7);
    memcpy(aad+2, f+4, 18);
    aad[20] = f[22] & 15;
    aad[21] = 0;
    nonce[0] = mgmt ? 16 : (qos ? (f[24] & 15) : 0);
    memcpy(nonce+1, f+10, 6);
    for (unsigned i=0; i<6; ++i) nonce[12-i] = pn >> (8*i);
    if (!qos) return 22;
    aad[22] = nonce[0];
    aad[23] = 0;
    return 24;
}

int wifi_protect(WifiKey *k, unsigned idx, uint8_t *f, const uint8_t *body, size_t len)
{
    if (!k->live || idx > 3 || k->tx >= UINT64_C(0xffffffffffff) || len > 1508) return -1;
    unsigned hdr = f[0] == 0x88 ? 26 : 24;
    uint64_t pn = ++k->tx;
    uint8_t *iv = f+hdr;
    f[1] |= 0x40;
    // ccmp_pn2hdr puts PN0 and PN1 before the reserved and key ID bytes.
    iv[0] = pn;
    iv[1] = pn>>8;
    iv[2] = 0;
    iv[3] = 0x20 | (idx<<6);
    WPA_PUT_LE32(iv+4, (uint32_t)(pn>>16));
    uint8_t aad[24], nonce[13];
    unsigned n = blocks(f, aad, nonce, pn);
    CcmBlocks buf;
    memcpy(buf.plain,body,len);
    int rc = aes_ccm_ae(k->key,16,nonce,8,buf.plain,len,aad,n,buf.cipher,iv+8+len);
    forced_memzero(buf.plain,len);
    if (rc) return -1;
    memcpy(iv+8,buf.cipher,len);
    return hdr+16+len;
}

int wifi_unprotect(WifiKey *k, unsigned idx, const uint8_t *f, size_t bytes, uint8_t *out)
{
    if (!k->live || idx>3 || bytes<40 || !(f[1]&0x40)) return -1;
    unsigned hdr = f[0] == 0x88 ? 26 : 24;
    if (bytes<hdr+16 || bytes>hdr+16+1508) return -1;
    const uint8_t *iv = f+hdr;
    if (iv[2] || iv[3] != (0x20 | idx<<6)) return -1;
    uint64_t pn = WPA_GET_LE16(iv) | ((uint64_t)WPA_GET_LE32(iv+4)<<16);
    uint8_t aad[24], nonce[13];
    unsigned n = blocks(f, aad, nonce, pn);
    uint64_t *last = &k->rx[nonce[0]];
    if (pn <= *last) return -1;
    size_t len = bytes-hdr-16;
    CcmBlocks buf;
    memcpy(buf.cipher,iv+8,len);
    int rc = aes_ccm_ad(k->key,16,nonce,8,buf.cipher,len,aad,n,iv+8+len,buf.plain);
    if (!rc) memcpy(out,buf.plain,len);
    forced_memzero(buf.plain,(len+15)&~(size_t)15);
    if (rc) return -1;
    *last = pn;
    return len;
}

bool wifi_group_management(WifiKey keys[2], const uint8_t *f, size_t n)
{
    if (n < 24+2+18 || !(f[4]&1) || (f[1]&0x40)) return false;
    const uint8_t *mmie = f+n-18;
    unsigned id = WPA_GET_LE16(mmie+2);
    if (mmie[0] != 76 || mmie[1] != 16 || id < 4 || id > 5) return false;
    WifiKey *k = &keys[id-4];
    uint64_t ipn = counter(mmie+4);
    if (!k->live || ipn <= k->rx[16]) return false;
    // bip_aad covers masked frame control and the three MAC addresses.
    uint8_t aad[20] = {f[0],f[1]&0xc7}, zeros[8] = {0}, tag[16];
    memcpy(aad+2,f+4,18);
    const uint8_t *parts[] = {aad,f+24,zeros};
    size_t sizes[] = {20,n-24-8,8};
    if (omac1_aes_128_vector(k->key,3,parts,sizes,tag) ||
        os_memcmp_const(tag,mmie+10,8)) return false;
    k->rx[16] = ipn;
    return true;
}
