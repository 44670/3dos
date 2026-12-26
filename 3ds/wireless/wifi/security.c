// SPDX-License-Identifier: GPL-3.0-only
// Port of the driver boundary of wpa_supplicant. Upstream owns SAE and the
// RSN key state machines. Key material never crosses the radio interface.
#include "includes.h"
#include "common.h"
#include "rsn_supp/wpa.h"
#include "common/sae.h"
#include "crypto/sha1.h"
#include "security.h"

static struct {
    struct wpa_sm *sm;
    struct sae_data sae;
    WifiSecurity *keys;
    enum wpa_states state;
    uint8_t own[6], ap[6];
} rsn;

static void state(void *ctx, enum wpa_states value) { rsn.state = value; }
static enum wpa_states current(void *ctx) { return rsn.state; }
static void failed(void *ctx) { rsn.keys->failed = true; }
static void disconnect(void *ctx, u16 code) { failed(ctx); }
static void authenticated(void *ctx) {}
static int beacon_known(void *ctx) { return 0; }
static void *network(void *ctx) { return ctx; }
static int bssid(void *ctx, u8 *out) { memcpy(out,rsn.ap,6); return 0; }
static int enable(void *ctx, const u8 *mac, int protect, int key) { return 0; }
// The radio has no separate key cache. The supplicant owns the PMKSA.
static int cache(void *ctx, void *profile, const u8 *ap, const u8 *id, const u8 *cache_id,
                 const u8 *pmk, size_t len, u32 lifetime, u8 threshold, int akmp) { return 0; }
static int forget(void *ctx, void *profile, const u8 *ap, const u8 *id, const u8 *cache_id) { return 0; }

static int install(void *ctx, int link, enum wpa_alg alg, const u8 *peer, int index,
                   int tx, const u8 *seq, size_t seq_len, const u8 *key, size_t len,
                   enum key_flag flags)
{
    WifiSecurity *s = ctx;
    WifiKey *k = NULL;
    // This port has one pairwise key slot. Decline the optional RX-only
    // preview so message 4 uses the current TX state until the real install.
    if (link >= 0 || (flags & KEY_FLAG_NEXT)) return -1;
    if (alg == WPA_ALG_CCMP) {
        if ((flags & KEY_FLAG_PAIRWISE) && !index && peer && !memcmp(peer,rsn.ap,6))
            k = &s->pair;
        else if ((flags & KEY_FLAG_GROUP) && (unsigned)index < 4)
            k = s->group+index;
    } else if (alg == WPA_ALG_BIP_CMAC_128 && s->pmf && (index == 4 || index == 5)) {
        k = s->management+(index-4);
    }
    if (!k || !wifi_key_set(k,key,len,seq,seq_len)) {
        s->failed = true;
        return -1;
    }
    return 0;
}

static u8 *allocate(void *ctx, u8 type, const void *data, u16 len, size_t *size, void **payload)
{
    u8 *p = os_zalloc(4u+len);
    if (!p) return NULL;
    p[0] = EAPOL_VERSION;
    p[1] = type;
    WPA_PUT_BE16(p+2,len);
    if (data) memcpy(p+4,data,len);
    *size = len+4u;
    if (payload) *payload = p+4;
    return p;
}

static int send_eapol(void *ctx, const u8 *dst, u16 proto, const u8 *data, size_t len)
{
    if (proto != 0x888e || memcmp(dst,rsn.ap,6) || rsn.keys->eapol(data,len)) {
        failed(ctx);
        return -1;
    }
    return 0;
}

void wifi_rsn_close(void)
{
    if (rsn.sm) wpa_sm_deinit(rsn.sm);
    sae_clear_data(&rsn.sae);
    if (rsn.keys) forced_memzero(rsn.keys,sizeof(*rsn.keys));
    forced_memzero(&rsn,sizeof(rsn));
}

// Use the same cipher and management-frame checks when listing and joining.
static unsigned modes(const uint8_t *ie, const uint8_t *x, bool *pmf)
{
    struct wpa_ie_data parsed;
    if (!ie || ie[1]<18 || wpa_parse_wpa_ie_rsn(ie,2+ie[1],&parsed) ||
        !(parsed.pairwise_cipher & WPA_CIPHER_CCMP) || parsed.group_cipher != WPA_CIPHER_CCMP)
        return 0;
    *pmf=(parsed.capabilities & WPA_CAPABILITY_MFPC)!=0;
    if ((!*pmf && (parsed.capabilities & WPA_CAPABILITY_MFPR)) ||
        (*pmf && parsed.mgmt_group_cipher != WPA_CIPHER_AES_128_CMAC) ||
        (x && (!x[1] || x[1] != (x[2]&15)+1))) return 0;
    unsigned offer=(parsed.key_mgmt & WPA_KEY_MGMT_PSK) ? WIFI_OFFER_PSK : 0;
    if (*pmf && (parsed.key_mgmt & WPA_KEY_MGMT_SAE)) offer|=WIFI_OFFER_SAE;
    return offer;
}

unsigned wifi_rsn_modes(const uint8_t *ie, const uint8_t *x)
{
    bool pmf;
    return modes(ie,x,&pmf);
}

bool wifi_rsn_open(WifiSecurity *keys, const WifiProfile *p, const uint8_t *mac, const uint8_t *ap,
                   const uint8_t *ie, const uint8_t *x)
{
    bool pmf;
    bool sae = p->mode == WIFI_PERSONAL_3;
    int auth = sae ? WPA_KEY_MGMT_SAE : WPA_KEY_MGMT_PSK;
    if (rsn.sm || !(modes(ie,x,&pmf) & (sae ? WIFI_OFFER_SAE : WIFI_OFFER_PSK))) return false;
    struct wpa_sm_ctx *ctx = os_zalloc(sizeof(*ctx));
    if (!ctx) return false;
    *ctx = (struct wpa_sm_ctx){
        .ctx=keys, .get_state=current, .set_state=state, .deauthenticate=disconnect,
        .reconnect=failed, .get_network_ctx=network, .get_bssid=bssid,
        .set_key=install, .get_beacon_ie=beacon_known, .alloc_eapol=allocate,
        .ether_send=send_eapol, .cancel_auth_timeout=authenticated, .mlme_setprotection=enable,
        .add_pmkid=cache, .remove_pmkid=forget,
    };
    struct wpa_sm *sm = wpa_sm_init(ctx);
    if (!sm) { os_free(ctx); return false; }
    rsn.sm = sm;
    rsn.keys = keys;
    keys->pmf = pmf;
    keys->h2e = sae && x && (x[2] & BIT(WLAN_RSNX_CAPAB_SAE_H2E));
    memcpy(rsn.own,mac,6);
    memcpy(rsn.ap,ap,6);
    struct rsn_supp_config config = {
        .network_ctx=keys, .allowed_pairwise_cipher=WPA_CIPHER_CCMP,
        .ssid=p->ssid, .ssid_len=p->ssid_len,
    };
    wpa_sm_set_config(sm,&config);
    wpa_sm_set_own_addr(sm,mac);
    wpa_sm_set_param(sm,WPA_PARAM_PROTO,WPA_PROTO_RSN);
    wpa_sm_set_param(sm,WPA_PARAM_RSN_ENABLED,1);
    wpa_sm_set_param(sm,WPA_PARAM_PAIRWISE,WPA_CIPHER_CCMP);
    wpa_sm_set_param(sm,WPA_PARAM_GROUP,WPA_CIPHER_CCMP);
    wpa_sm_set_param(sm,WPA_PARAM_KEY_MGMT,auth);
    wpa_sm_set_param(sm,WPA_PARAM_MFP,pmf ? MGMT_FRAME_PROTECTION_REQUIRED : NO_MGMT_FRAME_PROTECTION);
    wpa_sm_set_param(sm,WPA_PARAM_MGMT_GROUP,pmf ? WPA_CIPHER_AES_128_CMAC : 0);
    wpa_sm_set_param(sm,WPA_PARAM_SAE_PWE,keys->h2e ? SAE_PWE_HASH_TO_ELEMENT : SAE_PWE_HUNT_AND_PECK);
    if (wpa_sm_set_ap_rsn_ie(sm,ie,2+ie[1]) || (x && wpa_sm_set_ap_rsnxe(sm,x,2+x[1]))) goto bad;
    if (!sae) {
        uint8_t pmk[32];
        int rc = pbkdf2_sha1((const char *)p->pass,p->ssid,p->ssid_len,4096,pmk,sizeof(pmk));
        if (!rc) wpa_sm_set_pmk(sm,pmk,sizeof(pmk),NULL,NULL);
        forced_memzero(pmk,sizeof(pmk));
        if (rc) goto bad;
    }
    return true;
bad:
    wifi_rsn_close();
    return false;
}

int wifi_rsn_elements(uint8_t *out, size_t capacity)
{
    size_t n = capacity;
    if (wpa_sm_set_assoc_wpa_ie_default(rsn.sm,out,&n) || n > capacity) return -1;
    size_t ext = capacity-n;
    if (wpa_sm_set_assoc_rsnxe_default(rsn.sm,out+n,&ext) || ext > capacity-n) return -1;
    return n+ext;
}

void wifi_rsn_associated(void)
{
    rsn.state = WPA_ASSOCIATED;
    wpa_sm_notify_assoc(rsn.sm,rsn.ap);
}

void wifi_rsn_eapol(const uint8_t *data, size_t n, bool encrypted)
{
    if (n < 4 || data[1] != IEEE802_1X_TYPE_EAPOL_KEY || WPA_GET_BE16(data+2) != n-4) return;
    wpa_sm_rx_eapol(rsn.sm,rsn.ap,data,n,encrypted ? FRAME_ENCRYPTED : FRAME_NOT_ENCRYPTED);
}

bool wifi_rsn_ready(void)
{
    WifiSecurity *k = rsn.keys;
    return k && !k->failed && rsn.state == WPA_COMPLETED && k->pair.live &&
           (k->group[0].live || k->group[1].live || k->group[2].live || k->group[3].live) &&
           (!k->pmf || k->management[0].live || k->management[1].live);
}

static int groups[] = {19, 0};

int wifi_sae_start(const WifiProfile *p, uint8_t *out, size_t capacity)
{
    struct sae_data *s = &rsn.sae;
    if (sae_set_group(s,groups[0])) return -1;
    s->akmp = WPA_KEY_MGMT_SAE;
    if (rsn.keys->h2e) {
        struct sae_pt *pt = sae_derive_pt(groups,p->ssid,p->ssid_len,p->pass,p->pass_len,NULL,0);
        if (!pt) return -1;
        int rc = sae_prepare_commit_pt(s,pt,rsn.own,rsn.ap,NULL,NULL);
        sae_deinit_pt(pt);
        if (rc) return -1;
    } else if (sae_prepare_commit(rsn.own,rsn.ap,p->pass,p->pass_len,s)) return -1;
    struct wpabuf *buf = wpabuf_alloc(SAE_COMMIT_MAX_LEN);
    if (!buf) return -1;
    int count = -1;
    if (!sae_write_commit(s,buf,NULL,NULL,0) && wpabuf_len(buf)<=capacity) {
        count = wpabuf_len(buf);
        memcpy(out,wpabuf_head(buf),count);
        s->state = SAE_COMMITTED;
    }
    wpabuf_clear_free(buf);
    return count;
}

int wifi_sae_commit(const uint8_t *data, size_t len, uint8_t *out, size_t capacity)
{
    struct sae_data *s = &rsn.sae;
    if (s->state != SAE_COMMITTED ||
        sae_parse_commit(s,data,len,NULL,NULL,groups,rsn.keys->h2e,NULL) ||
        sae_process_commit(s)) return -1;
    struct wpabuf *buf = wpabuf_alloc(SAE_CONFIRM_MAX_LEN);
    if (!buf) return -1;
    int count = -1;
    if (!sae_write_confirm(s,buf) && wpabuf_len(buf)<=capacity) {
        count = wpabuf_len(buf);
        memcpy(out,wpabuf_head(buf),count);
        s->state = SAE_CONFIRMED;
    }
    wpabuf_clear_free(buf);
    return count;
}

bool wifi_sae_confirm(const uint8_t *data, size_t len)
{
    struct sae_data *s = &rsn.sae;
    if (s->state != SAE_CONFIRMED || sae_check_confirm(s,data,len,NULL) || s->pmk_len != 32) return false;
    wpa_sm_set_pmk(rsn.sm,s->pmk,s->pmk_len,s->pmkid,rsn.ap);
    sae_clear_data(s);
    return !rsn.keys->failed;
}
