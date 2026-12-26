// SPDX-License-Identifier: GPL-3.0-only
// One in-flight command, one host reader, and no sharing with another radio app.
#pragma once
#include "fcs.h"
#include "netif.h"
#include "station.h"
_Static_assert((unsigned)WLAN_FRAME==WIFI_MPDU,"frame size");

static struct {
    uint32_t serial, consumed, ping, bad_fcs, pending, submitted;
    uint32_t rx_offset, rx_count, rates, code, sent_code, duration;
    bool online;
    uint8_t packet[WLAN_RX_BYTES];
} driver;

// Linux v6.12 ath6kl/target.h gives the register offsets. In sdio.c,
// ath6kl_set_addrwin_reg writes the low byte last to trigger the transfer.
// Set all address bytes at the start of each slice and at page boundaries.
enum { WINDOW_DATA=0x474, WINDOW_READ=0x47c, RX_SLICE=256 };

static Result readPacket(u32 address, u8 *dst, unsigned size)
{
    for (unsigned i=0;i<size;i+=4) {
        u32 word;
        u8 lo=address+i;
        if (!i || !lo) {
            TRY(readTargetWord(address+i,&word));
        } else {
            TRY(direct(1,WINDOW_READ,true,&lo));
            TRY(hifReadBytes(WINDOW_DATA,&word,sizeof(word)));
        }
        memcpy(dst+i,&word,4);
    }
    return 0;
}

static Result writeBytes(u32 address, const void *src, unsigned size)
{
    for (unsigned i=0;i<size;i+=4) {
        u32 word=0;
        memcpy(&word,(const u8 *)src+i,size-i<4 ? size-i : 4);
        u8 lo=address+i;
        if (!i || !lo || address<WLAN_TX || address>=WLAN_TX+WLAN_FRAME) {
            TRY(writeTargetWord(address+i,word));
        } else {
            // One incrementing CMD53 reaches the write trigger at 0x478
            // immediately after the four data bytes. Only use it for TX.
            u8 burst[5];
            memcpy(burst,&word,4);
            burst[4]=lo;
            TRY(hifWriteBytes(WINDOW_DATA,burst,sizeof(burst)));
        }
    }
    return 0;
}

// Do not reuse the command or TX buffer until the resident publishes done.
// A busy radio can defer a TCP poll without waiting for an over-air ACK.
static int32_t driver_ready(void)
{
    if (!driver.online) return HIF_ERROR;
    if (!driver.pending) return 1;
    u32 seen,state;
    TRY(readTargetWord(WLAN_FIELD(done),&seen));
    if (seen!=driver.serial)
        return (u32)sdioNow()-driver.submitted>=1000000u ? HIF_TIMEOUT : 0;
    TRY(readTargetWord(WLAN_FIELD(state),&state));
    if (state!=(driver.pending==WLAN_STOP ? WLAN_STOPPED : WLAN_RUNNING)) return HIF_ERROR;
    driver.pending=0;
    return 1;
}

static int wait_command(void)
{
    int ready;
    do { ready=driver_ready(); } while (!ready);
    return ready<0 ? ready : 0;
}

static int post(unsigned op)
{
    if (driver.pending) return HIF_ERROR;
    TRY(writeTargetWord(WLAN_FIELD(op),op));
    driver.pending=op;
    driver.submitted=(u32)sdioNow();
    TRY(writeTargetWord(WLAN_FIELD(serial),++driver.serial));
    if (op==WLAN_SEND && wifi_stage()==WIFI_ONLINE) return 0;
    return wait_command();
}

static int select_network(const uint8_t ap[6], uint16_t aid)
{
    TRY(writeBytes(WLAN_FIELD(bssid),ap,6));
    TRY(writeTargetWord(WLAN_FIELD(aid),aid));
    return post(WLAN_SELECT);
}

static int send_frame(const uint8_t *frame, size_t n)
{
    if (n<24 || n>WLAN_FRAME || driver_ready()<=0) return HIF_ERROR;
    // Management and association traffic always use the basic CCK rate.
    bool data=frame[0]==8 && wifi_stage()==WIFI_ONLINE;
    unsigned code=data ? driver.code : 0x1a;
    if (code!=driver.sent_code) {
        TRY(writeTargetWord(WLAN_FIELD(request_code),code));
        driver.sent_code=code;
    }
    unsigned duration=data ? driver.duration : 258;
    u8 first[4]={frame[0],frame[1],duration,duration>>8};
    TRY(writeBytes(WLAN_TX,first,4));
    TRY(writeBytes(WLAN_TX+4,frame+4,n-4));
    TRY(writeTargetWord(WLAN_FIELD(tx_len),n));
    return post(WLAN_SEND);
}

static int driver_start(const WifiProfile *profile, const uint8_t mac[6])
{
    WlanExchange x={.ssid_len=profile ? profile->ssid_len : WLAN_PASSIVE};
    if (driver.online || (profile && !x.ssid_len) || x.ssid_len>sizeof(x.ssid)) return HIF_ERROR;
    memset(&driver,0,sizeof(driver));
    if (profile) memcpy(x.ssid,profile->ssid,x.ssid_len);
    memcpy(x.addr,mac,6);
    x.channel=boot_channel;
    x.request_code=0x1a;
    TRY(launch(&x));
    TRY(readTargetWord(WLAN_FIELD(rates),&driver.rates));
    driver.code=driver.sent_code=0x1a;
    driver.duration=258;
    driver.online=true;
    return 0;
}

static void driver_finish(void)
{
    if (!driver.online) return;
    int result=wait_command();
    if (!result && wifi_stage()==WIFI_ONLINE && wifi_notify_leave()) result=wait_command();
    if (!result) result=post(WLAN_STOP);
    driver.online=false;
    WlanExchange x;
    if (!readWords(MAILBOX,&x,sizeof(x))) {
        printf("WiFi radio state=%lu stop=%d RX=%lu skipped=%lu dropped=%lu full=%lu FCS=%lu ACK=%lu missed=%lu\n",
               (unsigned long)x.state,result,(unsigned long)x.received,(unsigned long)x.skipped,
               (unsigned long)x.bad,(unsigned long)x.overflow,(unsigned long)driver.bad_fcs,
               (unsigned long)x.acked,(unsigned long)x.missed);
        printf("WiFi status RX=%08lx/%08lx TX=%08lx/%08lx rates=%08lx\n",
               (unsigned long)x.rx_status[0],(unsigned long)x.rx_status[1],
               (unsigned long)x.tx_status[0],(unsigned long)x.tx_status[1],(unsigned long)x.rates);
    }
}

static int read_frame(void)
{
    u32 now=wifi_net_millis();
    if (now-driver.ping>=250) {
        driver.ping=now;
        u32 state;
        TRY(readTargetWord(WLAN_FIELD(state),&state));
        if (state!=WLAN_RUNNING) return -1;
        TRY(writeTargetWord(WLAN_FIELD(heartbeat),now));
        if (cancelled()) return -1;
    }
    // Keep ownership of the slot until the entire frame has crossed SDIO.
    // Yield between slices so a poll can also send a frame and service input.
    unsigned index=driver.consumed&(WLAN_SLOTS-1);
    if (!driver.rx_offset) {
        u32 produced, count;
        TRY(readTargetWord(WLAN_FIELD(produced),&produced));
        if (produced==driver.consumed) return 0;
        if (produced-driver.consumed>WLAN_SLOTS) return -1;
        TRY(readTargetWord(WLAN_FIELD(length)+index*4,&count));
        if (count<24+WLAN_FCS || count>sizeof(driver.packet)) return -1;
        driver.rx_count=count;
    }
    unsigned offset=driver.rx_offset, rest=((driver.rx_count+3)&~3u)-offset;
    unsigned n=rest>RX_SLICE ? RX_SLICE : rest;
    TRY(readPacket(WLAN_RX+index*WLAN_RX_BYTES+offset,driver.packet+offset,n));
    if (n<rest) {
        driver.rx_offset+=n;
        return 0;
    }
    TRY(writeTargetWord(WLAN_FIELD(consumed),driver.consumed+1));
    ++driver.consumed;
    driver.rx_offset=0;
    unsigned len=wlan_check_frame(driver.packet,driver.rx_count);
    if (!len) { ++driver.bad_fcs; return 0; }
    return (int)len;
}

int32_t wifi_net_read(uint8_t *ethernet, size_t size)
{
    if (ethernet && size<WIFI_ETHERNET) return -1;
    int ready=driver_ready();
    if (ready<=0) return ready;
    if (!wifi_step()) return -1;
    if (driver.pending) return 0;
    int len=read_frame();
    return len>0 ? wifi_receive(driver.packet,len,ethernet) : len;
}

int32_t wifi_net_write(const uint8_t *ethernet, size_t size)
{
    return driver.online ? wifi_transmit(ethernet,size) : -1;
}
