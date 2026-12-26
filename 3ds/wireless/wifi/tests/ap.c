// SPDX-License-Identifier: GPL-3.0-only
// In-memory infrastructure BSS backed by the upstream hostapd authenticator.
// Only generated frames enter this fixture. It has no RF or driver access.
#include "includes.h"
#include "common.h"
#include "ap/wpa_auth.h"
#include "common/sae.h"
#include "crypto/sha1.h"
#include "crypto/aes_wrap.h"
#include "security.h"
#include "ap.h"
#include <assert.h>

static const uint8_t ap[6]={2,5,6,7,8,9}, client[6]={2,15,18,22,10,43};
static const uint8_t snap[6]={0xaa,0xaa,3,0,0,0};
static struct wpa_authenticator *auth;
static struct wpa_state_machine *peer;
static WifiKey pair, group[4], management[2];
static int group_id, mgmt_id, selected;
static uint8_t psk[32], pmkid[16], packet[WIFI_MPDU], eapol[WIFI_MPDU];
static size_t count, reply_len;
static bool authorized;
static unsigned link_stage;

static int station_send(const uint8_t *p,size_t n)
{
    assert(!count && n<=sizeof(packet));
    memcpy(packet,p,n);
    count=n;
    return 0;
}

static int select_bss(const uint8_t *addr,uint16_t aid)
{
    assert(!memcmp(addr,ap,6) && aid<=1);
    selected=aid;
    return 0;
}

static void disconnect(void *ctx,const u8 *addr,u16 reason)
{
    fprintf(stderr,"Authenticator disconnected, reason %u\n",reason);
    abort();
}

static void set_eapol(void *ctx, const u8 *addr, wpa_eapol_variable v, int value)
{
    if (v==WPA_EAPOL_authorized) authorized=value;
}

static const u8 *get_psk(void *ctx, const u8 *addr, const u8 *p2p, const u8 *prev, size_t *len, int *vlan)
{
    if (prev) return NULL;
    if (len) *len=sizeof(psk);
    return psk;
}

static int key(void *ctx,int vlan,enum wpa_alg alg,const u8 *addr,int id,u8 *data,size_t len,enum key_flag flags)
{
    if (alg==WPA_ALG_NONE) return 0;
    WifiKey *k = NULL;
    if (alg==WPA_ALG_CCMP && (flags&KEY_FLAG_PAIRWISE)) k=&pair;
    else if (alg==WPA_ALG_CCMP && (unsigned)id<4) k=&group[group_id=id];
    else if (alg==WPA_ALG_BIP_CMAC_128 && (id==4 || id==5)) k=&management[(mgmt_id=id)-4];
    assert(k && wifi_key_set(k,data,len,NULL,0));
    return 0;
}

static int send_eapol(void *ctx,const u8 *addr,const u8 *p,size_t n,int encrypt)
{
    assert(!reply_len && n<=sizeof(eapol) && !memcmp(addr,client,6));
    memcpy(eapol,p,n);
    reply_len=n;
    return 0;
}

static int seqnum(void *ctx,const u8 *addr,int index,u8 *out)
{
    memset(out,0,6);
    return 0;
}

static int each(void *ctx,int (*cb)(struct wpa_state_machine *,void *),void *arg)
{
    return peer ? cb(peer,arg) : 0;
}

static const struct wpa_auth_callbacks callbacks={
    .disconnect=disconnect,.set_eapol=set_eapol,.get_psk=get_psk,.set_key=key,
    .get_seqnum=seqnum,.send_eapol=send_eapol,.for_each_sta=each,
};

static void header(uint8_t *p,int subtype)
{
    memset(p,0,24);
    p[0]=subtype;
    memcpy(p+4,client,6);
    memcpy(p+10,ap,6);
    memcpy(p+16,ap,6);
}

static void deliver(uint8_t *p,size_t n)
{
    assert(!wifi_receive(p,n,NULL));
    assert(wifi_step());
}

static void sae_exchange(const WifiProfile *p, bool h2e)
{
    int groups[]={19,0};
    struct sae_data s={0};
    uint8_t f[WIFI_MPDU];
    assert(wifi_stage()==WIFI_AUTH && count>=30 && packet[0]==0xb0);
    assert(WPA_GET_LE16(packet+24)==3 && WPA_GET_LE16(packet+26)==1);
    assert(WPA_GET_LE16(packet+28)==(h2e ? WLAN_STATUS_SAE_HASH_TO_ELEMENT : 0));
    assert(!sae_set_group(&s,19));
    s.akmp=WPA_KEY_MGMT_SAE;
    if (h2e) {
        struct sae_pt *pt=sae_derive_pt(groups,p->ssid,p->ssid_len,p->pass,p->pass_len,NULL,0);
        assert(pt && !sae_prepare_commit_pt(&s,pt,ap,client,NULL,NULL));
        sae_deinit_pt(pt);
    } else assert(!sae_prepare_commit(ap,client,p->pass,p->pass_len,&s));
    assert(!sae_parse_commit(&s,packet+30,count-30,NULL,NULL,groups,h2e,NULL));
    assert(!sae_process_commit(&s));
    struct wpabuf *buf=wpabuf_alloc(SAE_COMMIT_MAX_LEN);
    assert(buf && !sae_write_commit(&s,buf,NULL,NULL,0));
    header(f,0xb0);
    memcpy(f+24,packet+24,6);
    memcpy(f+30,wpabuf_head(buf),wpabuf_len(buf));
    count=0;
    deliver(f,30+wpabuf_len(buf));
    wpabuf_clear_free(buf);
    assert(wifi_stage()==WIFI_SAE_CONFIRM && count>=30 && WPA_GET_LE16(packet+26)==2);
    assert(!sae_check_confirm(&s,packet+30,count-30,NULL));
    buf=wpabuf_alloc(SAE_CONFIRM_MAX_LEN);
    assert(buf && !sae_write_confirm(&s,buf));
    assert(s.pmk_len==sizeof(psk));
    memcpy(psk,s.pmk,sizeof(psk));
    memcpy(pmkid,s.pmkid,sizeof(pmkid));
    assert(!wpa_auth_pmksa_add_sae(auth,client,s.pmk,s.pmk_len,s.pmkid,WPA_KEY_MGMT_SAE,false,0));
    memcpy(f+24,packet+24,6);
    memcpy(f+30,wpabuf_head(buf),wpabuf_len(buf));
    count=0;
    deliver(f,30+wpabuf_len(buf));
    wpabuf_clear_free(buf);
    sae_clear_data(&s);
}

void ap_connect(unsigned mode,bool pmf,bool h2e,bool mixed,uint32_t *clock)
{
    WifiProfile p={.ssid="echo",.ssid_len=4,.pass="example-only",.pass_len=12,.channel=5,.mode=mode};
    if (mode==2) assert(!pbkdf2_sha1((char *)p.pass,p.ssid,p.ssid_len,4096,psk,sizeof(psk)));
    bool sae=mode==3;
    struct wpa_auth_config config = {
        .wpa=WPA_PROTO_RSN, .wpa_key_mgmt=sae ? WPA_KEY_MGMT_SAE : WPA_KEY_MGMT_PSK,
        .rsn_pairwise=WPA_CIPHER_CCMP, .wpa_pairwise=WPA_CIPHER_CCMP,.wpa_group=WPA_CIPHER_CCMP,
        .ieee80211w=pmf ? MGMT_FRAME_PROTECTION_REQUIRED : NO_MGMT_FRAME_PROTECTION,
        .group_mgmt_cipher=WPA_CIPHER_AES_128_CMAC,.sae_require_mfp=sae,
        .sae_pwe=h2e ? SAE_PWE_HASH_TO_ELEMENT : SAE_PWE_HUNT_AND_PECK,
        .wpa_group_update_count=4,.wpa_pairwise_update_count=4,.eapol_version=2,
        .ssid="echo",.ssid_len=4,
    };
    config.wpa_group_rekey=60;
    if (mixed) {
        config.wpa_key_mgmt=WPA_KEY_MGMT_PSK|WPA_KEY_MGMT_SAE;
        config.ieee80211w=MGMT_FRAME_PROTECTION_OPTIONAL;
        config.sae_pwe=SAE_PWE_BOTH;
    }
    auth=wpa_init(ap,&config,&callbacks,NULL);
    assert(auth && !wpa_init_keys(auth));
    uint8_t f[WIFI_MPDU]={0};
    header(f,0x80);
    memset(f+4,255,6);
    WPA_PUT_LE16(f+34,0x431);
    memcpy(f+36,(uint8_t[]){0,4,'e','c','h','o',3,1,5},9);
    // Exercise a short rate set, an optional unknown rate, and a full
    // two-element b/g offer with an SAE membership selector.
    const uint8_t basic[]={0x82,0x84,11,22,12,18,24,36,48,72,96,108};
    unsigned offered=sae ? 8 : 4;
    f[45]=WLAN_EID_SUPP_RATES;
    f[46]=offered;
    memcpy(f+47,basic,offered);
    size_t offset=47+offered;
    f[offset++]=WLAN_EID_EXT_SUPP_RATES;
    f[offset++]=(sae ? 4 : 0)+1;
    if (sae) { memcpy(f+offset,basic+8,4); offset+=4; }
    f[offset++]=sae && h2e ? 128|BSS_MEMBERSHIP_SELECTOR_SAE_H2E_ONLY : 7;
    size_t n;
    const u8 *ies=wpa_auth_get_wpa_ie(auth,&n);
    assert(ies && n>18 && n<512);
    memcpy(f+offset,ies,n);
    WifiNetwork found;
    assert(wifi_scan_beacon(f,offset+n,5,&found));
    assert(found.ssid_len==4 && !memcmp(found.ssid,"echo",4) && found.channel==5);
    assert(found.modes==(mixed ? WIFI_OFFER_PSK|WIFI_OFFER_SAE :
                         sae ? WIFI_OFFER_SAE : WIFI_OFFER_PSK));
    assert(!wifi_scan_beacon(f,offset+n,4,&found));
    for (size_t i=0;i<offset+2+ies[1];++i) assert(!wifi_scan_beacon(f,i,5,&found));
    f[38]=0;
    assert(!wifi_scan_beacon(f,offset+n,5,&found));
    f[38]='e';
    assert(wifi_stage()==WIFI_OFF && !count);
    WifiRadio radio={station_send,select_bss};
    if (!mixed) {
        // Explicit profiles never downgrade, even for a matching name.
        WifiProfile wrong=p;
        wrong.mode=sae ? 2 : 3;
        assert(wifi_join(&wrong,client,&radio));
        deliver(f,offset+n);
        assert(wifi_stage()==WIFI_WAIT_AP && !count);
        wifi_leave();
    }
    assert(wifi_join(&p,client,&radio));
    for (size_t i=0;i<offset+2+ies[1];++i) deliver(f,i);
    f[47]=128|BSS_MEMBERSHIP_SELECTOR_HT_PHY;
    deliver(f,offset+n);
    if (sae && !h2e) {
        f[47]=128|BSS_MEMBERSHIP_SELECTOR_SAE_H2E_ONLY;
        deliver(f,offset+n);
    }
    f[47]=basic[0];
    assert(wifi_stage()==WIFI_WAIT_AP && !count);
    deliver(f,offset+n);
    assert(wifi_stage()==WIFI_AUTH);
    if (sae) sae_exchange(&p,h2e);
    else {
        assert(count==30 && packet[0]==0xb0 && !WPA_GET_LE16(packet+24));
        count=0;
        header(f,0xb0);
        memcpy(f+24,(uint8_t[]){0,0,2,0,0,0},6);
        deliver(f,30);
    }
    assert(wifi_stage()==WIFI_ASSOC && count>=40 && packet[0]==0);
    if (clock) {
        // The AP asks us to wait 1000 TU while it checks a previous session.
        uint16_t seq=WPA_GET_LE16(packet+22);
        count=0;
        header(f,0x10);
        memcpy(f+24,(uint8_t[]){17,0,30,0,0,0,56,5,3,0xe8,3,0,0},13);
        deliver(f,37);
        *clock+=1023;
        assert(wifi_step() && !count && wifi_stage()==WIFI_ASSOC);
        ++*clock;
        assert(wifi_step() && count>=40 && packet[0]==0 && !(packet[1]&8));
        assert(WPA_GET_LE16(packet+22)!=seq);
    }
    assert(packet[34]==WLAN_EID_SUPP_RATES && packet[35]==offered);
    assert(!memcmp(packet+36,basic,offered));
    if (sae) {
        assert(packet[44]==WLAN_EID_EXT_SUPP_RATES && packet[45]==4);
        assert(!memcmp(packet+46,basic+8,4));
    }
    assert(packet[sae ? 50 : 40]==WLAN_EID_RSN);
    peer=wpa_auth_sta_init(auth,client,NULL);
    assert(peer);
    wpa_auth_set_auth_alg(peer,sae ? WLAN_AUTH_SAE : WLAN_AUTH_OPEN);
    const u8 *rsn=NULL,*ext=NULL;
    for (size_t i=28;i<count;i+=2+packet[i+1]) {
        assert(i+2<=count && i+2+packet[i+1]<=count);
        if (packet[i]==48) rsn=packet+i;
        if (packet[i]==244) ext=packet+i;
    }
    assert(rsn);
    enum wpa_validate_result status=wpa_validate_wpa_ie(auth,peer,2432,rsn,2+rsn[1],
        ext,ext ? 2+ext[1] : 0,NULL,0,NULL,0,NULL,false);
    if (status!=WPA_IE_OK) fprintf(stderr,"Association validation %d\n",status);
    assert(status==WPA_IE_OK && !!wpa_auth_uses_mfp(peer)==pmf);
    if (sae) wpa_auth_add_sae_pmkid(peer,pmkid);
    count=0;
    header(f,0x10);
    memcpy(f+24,(uint8_t[]){17,0,0,0,1,192},6);
    deliver(f,30);
    assert(selected==1 && wifi_stage()==WIFI_EAPOL);
    assert(!wpa_auth_sta_associated(auth,peer));
    for (int i=0;i<2;++i) {
        wifi_timers();
        if (!reply_len) fprintf(stderr,"Missing AP message %d, key_mgmt=%d, cache=%d\n",1+i*2,wpa_auth_sta_key_mgmt(peer),wpa_auth_sta_get_pmksa(peer)!=NULL);
        assert(reply_len);
        header(f,8);
        f[1]=2;
        memcpy(f+24,snap,6);
        WPA_PUT_BE16(f+30,0x888e);
        memcpy(f+32,eapol,reply_len);
        n=reply_len;
        reply_len=0;
        deliver(f,32+n);
        assert(count>32 && packet[0]==8 && packet[1]==1 && !memcmp(packet+24,snap,6));
        wpa_receive(auth,peer,packet+32,count-32);
        count=0;
    }
    wifi_timers();
    assert(wifi_stage()==WIFI_ONLINE && wpa_auth_pairwise_set(peer) && pair.live && authorized);
    assert(group[group_id].live && (!pmf || management[mgmt_id-4].live));
    link_stage=pmf ? 2 : 1;
    printf("WPA%u-Personal %s PMF=%u mixed=%u, hostapd authorized\n",mode,sae ? (h2e ? "H2E" : "SAE") : "PSK",pmf,mixed);
}

void ap_check_leave(void)
{
    assert(authorized && !count && wifi_notify_leave());
    assert(packet[0]==0xc0 && !memcmp(packet+4,ap,6));
    assert(!memcmp(packet+10,client,6) && !memcmp(packet+16,ap,6));
    u8 reason[2];
    if (link_stage==2) {
        assert(count==42 && packet[1]==0x40);
        assert(wifi_unprotect(&pair,0,packet,count,reason)==2);
    } else {
        assert(count==26 && !packet[1]);
        memcpy(reason,packet+24,2);
    }
    assert(WPA_GET_LE16(reason)==WLAN_REASON_DEAUTH_LEAVING);
    count=0;
    assert(!wifi_notify_leave() && !count);
}

void ap_close(void)
{
    wifi_leave();
    wpa_auth_sta_deinit(peer);
    peer=NULL;
    wpa_deinit(auth);
    auth=NULL;
    authorized=false;
    memset(&pair,0,sizeof(pair));
    memset(group,0,sizeof(group));
    memset(management,0,sizeof(management));
    mgmt_id=group_id=selected=count=reply_len=link_stage=0;
    forced_memzero(pmkid,sizeof(pmkid));
    forced_memzero(psk,sizeof(psk));
}

static size_t data_frame(const uint8_t *eth, size_t n, uint8_t *f, bool qos)
{
    assert(n>=14 && n<=1514);
    header(f,qos ? 0x88 : 8);
    f[1]=2;
    memcpy(f+4,eth,6);
    memcpy(f+16,eth+6,6);
    if (qos) { f[24]=3; f[25]=0; }
    uint8_t llc[1508];
    memcpy(llc,snap,6);
    memcpy(llc+6,eth+12,n-12);
    bool multicast=(eth[0]&1)!=0;
    int len=wifi_protect(multicast ? &group[group_id] : &pair,
                         multicast ? group_id : 0,f,llc,n-6);
    assert(len>0);
    return len;
}

int ap_downlink(const uint8_t *frame,size_t n,uint8_t *decoded)
{
    uint8_t f[WIFI_MPDU];
    size_t size=data_frame(frame,n,f,false);
    assert(wifi_step());
    int bytes=wifi_receive(f,size,decoded);
    assert(bytes==(int)n && !memcmp(decoded,frame,n));
    return bytes;
}

int ap_uplink(const uint8_t *frame,size_t n,uint8_t *decoded)
{
    assert(wifi_step() && wifi_transmit(frame,n)==(int)n);
    assert(count==n+34 && packet[0]==8 && packet[1]==0x41);
    uint8_t llc[1508];
    int len=wifi_unprotect(&pair,0,packet,count,llc);
    assert(len==(int)n-6 && !memcmp(llc,snap,6));
    memcpy(decoded,packet+16,6);
    memcpy(decoded+6,packet+10,6);
    memcpy(decoded+12,llc+6,len-6);
    assert(!memcmp(decoded,frame,n));
    count=0;
    return n;
}

void ap_beacon(void)
{
    uint8_t f[36]={0};
    header(f,0x80);
    memset(f+4,255,6);
    WPA_PUT_LE16(f+34,0x431);
    deliver(f,sizeof(f));
}

void ap_rekey(void)
{
    int old_group=group_id, old_mgmt=mgmt_id;
    wifi_timers();
    assert(reply_len && reply_len<=1500);
    uint8_t eth[1514], f[WIFI_MPDU], llc[1508];
    memcpy(eth,client,6);
    memcpy(eth+6,ap,6);
    WPA_PUT_BE16(eth+12,0x888e);
    memcpy(eth+14,eapol,reply_len);
    int n=data_frame(eth,14+reply_len,f,false);
    reply_len=0;
    deliver(f,n);
    assert(count>40 && packet[0]==8 && packet[1]==0x41);
    int len=wifi_unprotect(&pair,0,packet,count,llc);
    assert(len>8 && !memcmp(llc,snap,6) && WPA_GET_BE16(llc+6)==0x888e);
    count=0;
    wpa_receive(auth,peer,llc+8,len-8);
    wifi_timers();
    assert(!reply_len && authorized && wifi_stage()==WIFI_ONLINE);
    assert(group_id!=old_group && (link_stage!=2 || mgmt_id!=old_mgmt));
}

void ap_check_data(void)
{
    uint8_t eth[1514]={0}, f[WIFI_MPDU], result[1514];
    memset(eth,255,6);
    memcpy(eth+6,ap,6);
    eth[12]=8;
    for (size_t i=14; i<sizeof(eth); ++i) eth[i]=i*33u;
    ap_downlink(eth,sizeof(eth),result);
    // A matching AP address does not make plaintext acceptable after join.
    header(f,8);
    f[1]=2;
    memcpy(f+24,snap,6);
    memcpy(f+30,eth+12,sizeof(eth)-12);
    assert(!wifi_receive(f,32+sizeof(eth)-14,result));
    memcpy(eth,client,6);
    size_t n=data_frame(eth,sizeof(eth),f,true);
    f[n-1]^=1;
    assert(!wifi_receive(f,n,result));
    f[n-1]^=1;
    assert(wifi_receive(f,n,result)==sizeof(eth) && !memcmp(result,eth,sizeof(eth)));
    assert(!wifi_receive(f,n,result));
    memcpy(eth,ap,6);
    memcpy(eth+6,client,6);
    ap_uplink(eth,sizeof(eth),result);
    // The station exposes only IPv4 and ARP to the client stack.
    WPA_PUT_BE16(eth+12,0x86dd);
    assert(wifi_transmit(eth,sizeof(eth))<0 && !count);
    memcpy(eth,client,6);
    memcpy(eth+6,ap,6);
    n=data_frame(eth,sizeof(eth),f,false);
    assert(!wifi_receive(f,n,result));
    if (link_stage!=2) return;
    // A link with negotiated PMF requires a protected SA Query and teardown.
    header(f,0xd0);
    uint8_t query[]={8,0,42,7};
    memcpy(f+24,query,4);
    deliver(f,28);
    assert(!count);
    int len=wifi_protect(&pair,0,f,query,4);
    assert(len==44);
    deliver(f,len);
    assert(count==44 && wifi_unprotect(&pair,0,packet,count,result)==4);
    assert(!memcmp(result,(uint8_t[]){8,1,42,7},4));
    count=0;
    header(f,0xc0);
    f[24]=3; f[25]=0;
    deliver(f,26);
    memset(f+4,255,6);
    memcpy(f+26,(uint8_t[]){76,16,mgmt_id,0,1},5);
    memset(f+31,0,13);
    uint8_t aad[20]={0xc0}, tag[16];
    memcpy(aad+2,f+4,18);
    size_t sizes[]={20,20};
    const uint8_t *parts[]={aad,f+24};
    assert(!omac1_aes_128_vector(management[mgmt_id-4].key,2,parts,sizes,tag));
    memcpy(f+36,tag,8);
    f[43]^=1;
    deliver(f,44);
    assert(wifi_stage()==WIFI_ONLINE);
    f[43]^=1;
    assert(wifi_receive(f,44,NULL)<0 && wifi_stage()==WIFI_FAILED);
}
