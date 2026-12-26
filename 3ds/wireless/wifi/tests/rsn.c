// SPDX-License-Identifier: GPL-3.0-only
#include "ap.h"
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "protection.h"
static uint32_t tick=UINT32_MAX-1000;
uint32_t wifi_net_millis(void) { return tick; }

// Fixed synthetic frames cross-checked with Python cryptography AESCCM, an
// eight-byte tag and independently assembled AAD. This checks byte order
// without relying on the peer fixture to agree with the station by design.
static void framing(uint8_t type,uint8_t flags,const uint8_t *body,
                    unsigned len,const uint8_t *expected)
{
    uint8_t f[WIFI_MPDU]={type,flags,1,2}, out[32], key[16];
    for (unsigned i=0;i<16;++i) key[i]=i;
    for (unsigned i=4;i<22;++i) f[i]=i-2;
    f[22]=0xf0;
    f[23]=0x42;
    f[24]=3;
    WifiKey k={0};
    assert(wifi_key_set(&k,key,16,NULL,0));
    k.tx=UINT64_C(0x010203040505);
    unsigned hdr=type==0x88 ? 26 : 24;
    int n=wifi_protect(&k,0,f,body,len);
    assert(n==(int)(hdr+16+len));
    assert(!memcmp(f+hdr,(uint8_t[]){6,5,0,0x20,4,3,2,1},8));
    assert(!memcmp(f+hdr+8,expected,len+8));
    assert(wifi_unprotect(&k,0,f,n,out)==(int)len && !memcmp(out,body,len));
    assert(wifi_key_set(&k,key,16,NULL,0) && k.tx==UINT64_C(0x010203040506));
    assert(wifi_unprotect(&k,0,f,n,out)<0);
}

static void check(unsigned mode,bool pmf,bool h2e,bool mixed)
{
    ap_connect(mode,pmf,h2e,mixed,&tick);
    // Run the authenticator's normal group rekey timer across a clock wrap.
    for (unsigned i=0;i<20;++i) {
        tick+=3000;
        ap_beacon();
    }
    ap_rekey();
    ap_check_data();
    if (!pmf) {
        // No more beacons or authenticated traffic from this BSS.
        tick+=10001;
        assert(!wifi_step() && wifi_stage()==WIFI_FAILED);
    }
    ap_close();
}

int main(void)
{
    framing(8,0x39,(uint8_t[]){0xaa,0xaa,3,0,0,0,8,0,0x45,0,0,20},12,
            (uint8_t[]){0xf2,0x33,0x6f,0x33,0x94,0x3b,0x0d,0x9f,0xb1,0x94,0x60,0x39,
                        0x85,0xf6,0x75,0x44,0x25,0xe2,0xe3,0x6e});
    framing(0x88,2,(uint8_t[]){0xaa,0xaa,3,0,0,0,8,6,0,1,8,0,6,4},14,
            (uint8_t[]){0xbe,0xb9,0x35,0xff,0x99,0x11,0x95,0x3c,0x9c,0x41,0x7c,0xd6,0x52,0x50,
                        0x20,0x48,0x84,0x79,0xf3,0x66,0xdc,0xf3});
    framing(0xd0,0,(uint8_t[]){8,1,0x13,0x57},4,
            (uint8_t[]){0x45,0xf4,0,0x73,0xb5,0xf6,0x35,0xbd,0x4b,0x41,0x63,0x54});
    check(2,false,false,false);
    check(2,true,false,false);
    check(3,true,false,false);
    check(3,true,true,false);
    check(2,true,false,true);
    check(3,true,true,true);
    for (unsigned mode=2;mode<=3;++mode) {
        ap_connect(mode,mode==3,mode==3,false,&tick);
        ap_check_leave();
        ap_close();
        assert(!wifi_notify_leave());
    }
    puts("Group rekey and protected data passed");
    fflush(stdout);
    return 0;
}
