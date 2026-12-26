// SPDX-License-Identifier: GPL-3.0-only
// Single BSS, infrastructure mode, 2.4 GHz legacy rates. The radio verifies
// the FCS and handles ACK timing. Only authenticated Ethernet reaches IP.
#include "includes.h"
#include "common.h"
#include "common/ieee802_11_defs.h"
#include "netif.h"
#include "security.h"

// Linux v6.12 net/wireless/util.c defines rfc1042_header. The two bytes
// following this LLC/SNAP prefix carry the Ethernet protocol number.
static const uint8_t snap[] = {0xaa,0xaa,3,0,0,0};
static const uint8_t broadcast[6] = {255,255,255,255,255,255};
static const uint8_t rates[] = {2,4,11,22,12,18,24,36,48,72,96,108};

static struct {
    WifiProfile profile;
    WifiRadio radio;
    WifiSecurity keys;
    enum WifiStage stage;
    uint8_t mac[6], ap[6], common[sizeof(rates)], rate_count;
    uint16_t capabilities, seq;
    uint32_t started, retry_at, last_ap;
    unsigned attempts;
    bool comeback, leaving;
    uint8_t request[512], packet[WIFI_MPDU], clear[1508];
    size_t request_len;
} sta;

static bool same(const uint8_t *a, const uint8_t *b) { return !memcmp(a,b,6); }

static bool network_type(uint16_t type)
{
    return type==0x0800 || type==0x0806; // IPv4 and ARP
}

static int fail(void)
{
    sta.stage = WIFI_FAILED;
    return -1;
}

static void header(uint8_t *p, uint8_t type, const uint8_t *dest)
{
    memset(p,0,24);
    p[0] = type;
    p[1] = type == 8 ? 1 : 0;
    memcpy(p+4,sta.ap,6);
    memcpy(p+10,sta.mac,6);
    memcpy(p+16,dest,6);
    WPA_PUT_LE16(p+22,(sta.seq++ & 4095)<<4);
}

static int send_request(void)
{
    if (++sta.attempts > 5 || sta.radio.send(sta.request,sta.request_len)) return fail();
    sta.retry_at = wifi_net_millis()+550;
    return 0;
}

static int request(enum WifiStage stage, size_t len)
{
    sta.stage = stage;
    sta.attempts = 0;
    sta.request_len = len;
    return send_request();
}

static int send_data(const uint8_t *dst, uint16_t type, const uint8_t *data, size_t len)
{
    if (len > 1500) return -1;
    uint8_t *p = sta.packet;
    header(p,8,dst);
    uint8_t *llc = sta.clear;
    memcpy(llc,snap,sizeof(snap));
    WPA_PUT_BE16(llc+6,type);
    memcpy(llc+8,data,len);
    int count;
    if (sta.keys.pair.live) count = wifi_protect(&sta.keys.pair,0,p,llc,len+8);
    else {
        if (type != 0x888e) return -1;
        memcpy(p+24,llc,len+8);
        count = 32+len;
    }
    return count<0 || sta.radio.send(p,count) ? fail() : 0;
}

static int eapol(const uint8_t *data, size_t len)
{
    return send_data(sta.ap,0x888e,data,len);
}

bool wifi_join(const WifiProfile *p, const uint8_t mac[6], const WifiRadio *radio)
{
    if (sta.stage != WIFI_OFF || !p || !mac || !radio || !radio->send || !radio->select ||
        !p->ssid_len || p->ssid_len>32 || !p->channel || p->channel>13 ||
        (p->mode!=WIFI_PERSONAL_2 && p->mode!=WIFI_PERSONAL_3) ||
        p->pass_len < (p->mode==WIFI_PERSONAL_2 ? 8 : 1) || p->pass_len>63 ||
        memchr(p->pass,0,p->pass_len) || (mac[0]&1) || same(mac,(uint8_t[6]){0})) return false;
    sta.radio = *radio;
    sta.profile = *p;
    sta.profile.pass[p->pass_len]=0;
    sta.stage = WIFI_WAIT_AP;
    sta.started = wifi_net_millis();
    memcpy(sta.mac,mac,6);
    return true;
}

bool wifi_notify_leave(void)
{
    if (sta.stage!=WIFI_ONLINE || sta.leaving || !wifi_rsn_ready()) return false;
    sta.leaving=true;
    // Linux v6.12 mac80211/mlme.c uses WLAN_REASON_DEAUTH_LEAVING on
    // local disconnect. Keep negotiated protection until this frame is sent.
    uint8_t reason[2], *f=sta.packet;
    WPA_PUT_LE16(reason,WLAN_REASON_DEAUTH_LEAVING);
    header(f,0xc0,sta.ap);
    int n=26;
    if (sta.keys.pmf) n=wifi_protect(&sta.keys.pair,0,f,reason,sizeof(reason));
    else memcpy(f+24,reason,sizeof(reason));
    return n>0 && sta.radio.send(f,n)==0;
}

void wifi_leave(void)
{
    wifi_rsn_close();
    forced_memzero(&sta,sizeof(sta));
}

enum WifiStage wifi_stage(void) { return sta.stage; }

bool wifi_step(void)
{
    if (sta.stage == WIFI_FAILED || sta.stage == WIFI_OFF) return false;
    wifi_timers();
    uint32_t now = wifi_net_millis();
    if (sta.keys.failed || (sta.stage == WIFI_ONLINE ? now-sta.last_ap>10000 : now-sta.started>15000))
        fail();
    else if (sta.stage>=WIFI_AUTH && sta.stage<=WIFI_ASSOC && (int32_t)(now-sta.retry_at)>=0) {
        if (sta.comeback) {
            // The AP answered the last request. Start a new sequence.
            sta.comeback=false;
            sta.request[1]&=~8u;
            WPA_PUT_LE16(sta.request+22,(sta.seq++ & 4095)<<4);
        } else sta.request[1] |= 8;
        send_request();
    }
    return sta.stage != WIFI_FAILED;
}

static int associate(void)
{
    uint8_t *p = sta.request;
    header(p,0,sta.ap);
    // ESS, privacy, short preamble and short slot where the AP permits them.
    WPA_PUT_LE16(p+24,17 | (sta.capabilities & 0x420));
    WPA_PUT_LE16(p+26,1);
    p[28]=0;
    p[29]=sta.profile.ssid_len;
    memcpy(p+30,sta.profile.ssid,sta.profile.ssid_len);
    size_t n=30+sta.profile.ssid_len;
    // Linux v6.12 net/mac80211/mlme.c ieee80211_assoc_add_rates selects
    // the intersection and places excess rates in the extended element.
    unsigned first=sta.rate_count<8 ? sta.rate_count : 8;
    p[n++]=WLAN_EID_SUPP_RATES; p[n++]=first;
    memcpy(p+n,sta.common,first); n+=first;
    if (sta.rate_count>first) {
        unsigned extra=sta.rate_count-first;
        p[n++]=WLAN_EID_EXT_SUPP_RATES; p[n++]=extra;
        memcpy(p+n,sta.common+first,extra); n+=extra;
    }
    int used=wifi_rsn_elements(p+n,sizeof(sta.request)-n);
    if (used<0) return fail();
    return request(WIFI_ASSOC,n+used);
}

static int beacon(const uint8_t *f, size_t len, uint8_t channel, WifiNetwork *scan)
{
    if (len<36 || !same(f+10,f+16) || (f[10]&1) || (!scan && same(f+10,sta.mac)) ||
        (WPA_GET_LE16(f+34)&19) != 17) return 0;
    const uint8_t *rsn=NULL, *ext=NULL, *name=NULL;
    uint8_t offered[sizeof(rates)]={0};
    bool have_rates=false, h2e_only=false, have_channel=false;
    for (size_t n=36; n<len;) {
        if (len-n<2 || f[n+1]>len-n-2) return 0;
        const uint8_t *ie = f+n;
        n+=2+ie[1];
        switch (ie[0]) {
        case 0: if (name) return 0; name=ie; break;
        case WLAN_EID_DS_PARAMS:
            if (have_channel || ie[1]!=1 || ie[2]!=channel) return 0;
            have_channel=true;
            break;
        case 48: if (rsn) return 0; rsn=ie; break;
        case 244: if (ext) return 0; ext=ie; break;
        case WLAN_EID_SUPP_RATES: case WLAN_EID_EXT_SUPP_RATES:
            if (!ie[1] || (ie[0]==WLAN_EID_SUPP_RATES && ie[1]>8)) return 0;
            have_rates=true;
            for (unsigned i=0; i<ie[1]; ++i) {
                uint8_t r=ie[2+i];
                // As in wpa_supplicant/events.c, the H2E-only membership
                // selector constrains SAE but is not a basic bit rate.
                if (r==(128|BSS_MEMBERSHIP_SELECTOR_SAE_H2E_ONLY)) {
                    h2e_only=true;
                    continue;
                }
                const uint8_t *entry=memchr(rates,r&127,sizeof(rates));
                if (entry) offered[entry-rates]|=r;
                else if (r&128) return 0;
            }
        }
    }
    if (!name || !name[1] || name[1]>32) return 0;
    bool needs_h2e=h2e_only && (!ext || !ext[1] || !(ext[2]&BIT(WLAN_RSNX_CAPAB_SAE_H2E)));
    uint8_t common[sizeof(rates)], count=0;
    for (unsigned i=0;i<sizeof(rates);++i)
        if (!have_rates || offered[i])
            common[count++]=have_rates ? offered[i] : rates[i];
    if (!count) return 0;
    if (scan) {
        // Neighbouring 2.4 GHz channels overlap. Only list an AP on the
        // channel it advertises and never present hidden names as choices.
        if (!have_channel || memchr(name+2,0,name[1])) return 0;
        unsigned modes=wifi_rsn_modes(rsn,ext);
        if (needs_h2e) modes&=~WIFI_OFFER_SAE;
        if (!modes) return 0;
        *scan=(WifiNetwork){.ssid_len=name[1],.channel=channel,.modes=modes};
        memcpy(scan->ssid,name+2,name[1]);
        return 1;
    }
    if (name[1]!=sta.profile.ssid_len || memcmp(name+2,sta.profile.ssid,name[1]) ||
        (needs_h2e && sta.profile.mode==WIFI_PERSONAL_3)) return 0;
    sta.rate_count=count;
    memcpy(sta.common,common,count);
    sta.keys.eapol=eapol;
    if (!wifi_rsn_open(&sta.keys,&sta.profile,sta.mac,f+10,rsn,ext)) return 0;
    memcpy(sta.ap,f+10,6);
    sta.capabilities=WPA_GET_LE16(f+34);
    if (sta.radio.select(sta.ap,0)) return fail();
    uint8_t *p=sta.request;
    header(p,0xb0,sta.ap);
    bool sae=sta.profile.mode==WIFI_PERSONAL_3;
    WPA_PUT_LE16(p+24,sae ? WLAN_AUTH_SAE : WLAN_AUTH_OPEN);
    WPA_PUT_LE16(p+26,1);
    WPA_PUT_LE16(p+28,sta.keys.h2e ? WLAN_STATUS_SAE_HASH_TO_ELEMENT : 0);
    int n=sae ? wifi_sae_start(&sta.profile,p+30,sizeof(sta.request)-30) : 0;
    forced_memzero(sta.profile.pass,sizeof(sta.profile.pass));
    if (n<0) return fail();
    return request(WIFI_AUTH,30+n);
}

bool wifi_scan_beacon(const uint8_t *f, size_t len, uint8_t channel, WifiNetwork *scan)
{
    return scan && f && len>=36 && len<=WIFI_MPDU && channel && channel<=13 &&
           f[0]==0x80 && !(f[1]&0x47) && !(f[22]&15) && same(f+4,broadcast) &&
           beacon(f,len,channel,scan)==1;
}

static int authentication(const uint8_t *b, size_t n)
{
    if (n<6) return 0;
    uint16_t alg=WPA_GET_LE16(b), seq=WPA_GET_LE16(b+2), status=WPA_GET_LE16(b+4);
    if (sta.profile.mode==WIFI_PERSONAL_2) {
        if (sta.stage!=WIFI_AUTH || alg!=WLAN_AUTH_OPEN || seq!=2) return 0;
        return status ? fail() : associate();
    }
    if (alg!=WLAN_AUTH_SAE) return 0;
    if (sta.stage==WIFI_AUTH && seq==1) {
        if (status != (sta.keys.h2e ? WLAN_STATUS_SAE_HASH_TO_ELEMENT : 0)) return fail();
        uint8_t *p=sta.request;
        header(p,0xb0,sta.ap);
        WPA_PUT_LE16(p+24,WLAN_AUTH_SAE);
        WPA_PUT_LE16(p+26,2);
        WPA_PUT_LE16(p+28,0);
        int used=wifi_sae_commit(b+6,n-6,p+30,sizeof(sta.request)-30);
        if (used<0) return fail();
        return request(WIFI_SAE_CONFIRM,30+used);
    }
    if (sta.stage==WIFI_SAE_CONFIRM && seq==2) {
        if (status || !wifi_sae_confirm(b+6,n-6)) return fail();
        return associate();
    }
    return 0;
}

// Linux v6.12 mac80211/mlme.c handles the association comeback timeout in
// units of 1024 us. Keep the initial join deadline and attempt limit.
static int comeback(const uint8_t *ies, size_t len)
{
    for (size_t pos=0;pos<len;) {
        if (len-pos<2 || ies[pos+1]>len-pos-2) return fail();
        const uint8_t *ie=ies+pos;
        if (ie[0]==WLAN_EID_TIMEOUT_INTERVAL) {
            if (ie[1]!=5 || ie[2]!=WLAN_TIMEOUT_ASSOC_COMEBACK) return fail();
            uint32_t tu=WPA_GET_LE32(ie+3);
            if (tu>15000) return fail();
            sta.retry_at=wifi_net_millis()+(tu*1024+999)/1000;
            sta.comeback=true;
            return 0;
        }
        pos+=2+ie[1];
    }
    return fail();
}

static int management(const uint8_t *f, size_t len, bool group)
{
    const uint8_t *b = f+24;
    size_t n=len-24;
    if ((f[1]&3) || !same(f+16,sta.ap)) return 0;
    if (!(f[1]&0x40) && !group) {
        if (f[0]==0xb0) return authentication(b,n);
        if (f[0]==0x10 && sta.stage==WIFI_ASSOC && n>=6) {
            if (WPA_GET_LE16(b+2)==WLAN_STATUS_ASSOC_REJECTED_TEMPORARILY)
                return comeback(b+6,n-6);
            uint16_t id=WPA_GET_LE16(b+4)&0x3fff;
            if (WPA_GET_LE16(b+2) || !id || id>2007 || sta.radio.select(sta.ap,id)) return fail();
            sta.stage=WIFI_EAPOL;
            wifi_rsn_associated();
            return 0;
        }
    }
    if (sta.stage!=WIFI_ONLINE || (f[0]!=0xc0 && f[0]!=0xa0 && f[0]!=0xd0)) return 0;
    if (sta.keys.pmf) {
        if (group) {
            if (!wifi_group_management(sta.keys.management,f,len)) return 0;
            n-=18;
        } else {
            int size=wifi_unprotect(&sta.keys.pair,0,f,len,sta.clear);
            if (size<0) return 0;
            b=sta.clear;
            n=size;
        }
    } else if (f[1]&0x40) return 0;
    if (f[0]!=0xd0) return n>=2 ? fail() : 0;
    if (!group && sta.keys.pmf && n==4 && b[0]==8 && b[1]==0) {
        // Protected SA Query response echoes just the transaction identifier.
        uint8_t reply[]={8,1,b[2],b[3]};
        header(sta.packet,0xd0,sta.ap);
        int size=wifi_protect(&sta.keys.pair,0,sta.packet,reply,sizeof(reply));
        if (size<0 || sta.radio.send(sta.packet,size)) return fail();
    }
    return 0;
}

int wifi_receive(const uint8_t *f, size_t len, uint8_t ethernet[WIFI_ETHERNET])
{
    if (sta.stage==WIFI_OFF || sta.stage==WIFI_FAILED) return -1;
    if (!f || len<24 || len>WIFI_MPDU || (f[1]&4) || (f[22]&15)) return 0;
    bool group=(f[4]&1)!=0;
    if (!group && !same(f+4,sta.mac)) return 0;
    if (sta.stage==WIFI_WAIT_AP)
        return f[0]==0x80 && !(f[1]&0x43) && same(f+4,broadcast) ?
               beacon(f,len,sta.profile.channel,NULL) : 0;
    if (!same(f+10,sta.ap)) return 0;
    if (f[0]==0x80 && len>=36 && same(f+16,sta.ap)) sta.last_ap=wifi_net_millis();
    if (!(f[0]&12)) return management(f,len,group);
    if (sta.stage<WIFI_EAPOL || (f[1]&3)!=2 || (f[0]!=8 && f[0]!=0x88)) return 0;
    unsigned hdr=f[0]==0x88 ? 26 : 24;
    if (len<hdr+8 || (hdr==26 && ((f[24]&128) || (f[1]&128)))) return 0;
    bool protected=(f[1]&0x40)!=0;
    uint8_t clear[1508];
    const uint8_t *p=f+hdr;
    size_t n=len-hdr;
    if (protected) {
        unsigned id=p[3]>>6;
        WifiKey *k=group ? &sta.keys.group[id] : &sta.keys.pair;
        if (!group && id) return 0;
        int size=wifi_unprotect(k,id,f,len,clear);
        if (size<8) return 0;
        p=clear;
        n=size;
        sta.last_ap=wifi_net_millis();
    }
    if (n>1508 || memcmp(p,snap,6)) return 0;
    uint16_t type=WPA_GET_BE16(p+6);
    if (type==0x888e) {
        if (group || !same(f+16,sta.ap) || (sta.stage==WIFI_ONLINE && !protected)) return 0;
        wifi_rsn_eapol(p+8,n-8,protected);
        if (sta.keys.failed) return fail();
        if (wifi_rsn_ready()) {
            sta.stage=WIFI_ONLINE;
            sta.last_ap=wifi_net_millis();
        }
        return 0;
    }
    if (!protected || sta.stage!=WIFI_ONLINE || !ethernet || !network_type(type)) return 0;
    // FromDS uses A1 for the destination and A3 for the original source.
    // See ieee80211_data_to_8023_exthdr in Linux net/wireless/util.c.
    memcpy(ethernet,f+4,6);
    memcpy(ethernet+6,f+16,6);
    memcpy(ethernet+12,p+6,n-6);
    return n+6;
}

int wifi_transmit(const uint8_t *ethernet, size_t n)
{
    if (sta.stage!=WIFI_ONLINE || !ethernet || n<14 || n>WIFI_ETHERNET ||
        !same(ethernet+6,sta.mac)) return -1;
    uint16_t type=WPA_GET_BE16(ethernet+12);
    if (!network_type(type)) return -1;
    return send_data(ethernet,type,ethernet+14,n-14) ? -1 : (int)n;
}

unsigned wifi_station_rates(const uint8_t **rates_out)
{
    *rates_out = sta.common;
    return sta.stage == WIFI_ONLINE ? sta.rate_count : 0;
}
