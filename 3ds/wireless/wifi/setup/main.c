// SPDX-License-Identifier: GPL-3.0-only
// A foreground settings application. No scan or session survives a page exit.
#include <stdio.h>
#include <stdlib.h>
#include "profile.h"

static bool write_profile(const WifiProfile *network)
{
    SavedWifi file={.version={'D','3','W','1'}};
    if (network) {
        if (!valid_profile(network)) return false;
        file.network=*network;
        memset(file.network.ssid+network->ssid_len,0,32-network->ssid_len);
        memset(file.network.pass+network->pass_len,0,64-network->pass_len);
    }
    int rc=d3_replace_file(PROFILE_FILE,&file,sizeof(file));
    wipe(&file,sizeof(file));
    return rc==0;
}

#define BG D3_RGB(19,23,38)
#define CARD D3_RGB(35,44,65)
#define FOCUS D3_RGB(33,69,77)
#define TEXT D3_RGB(251,247,228)
#define GRAY D3_RGB(168,185,208)
#define MINT D3_RGB(74,232,191)
#define GOLD D3_RGB(255,208,99)
#define RED D3_RGB(255,132,108)
#define TOP D3_TOP
#define BOT D3_BOTTOM

enum Page { LIST, PASSWORD, SAVED, FORGET, RESULT };
enum { ROWS=5, MAX_NETWORKS=48 };
static WifiNetwork networks[MAX_NETWORKS];
static WifiProfile saved, edit;
static int count, selected, key, layout, stored;
static enum Page page;
static const char *message;
static bool error, cancel, held, reveal;
static uint64_t previous;

static const char keys[][41]={
    "1234567890" "qwertyuiop" "asdfghjkl-" "zxcvbnm._@",
    "1234567890" "QWERTYUIOP" "ASDFGHJKL-" "ZXCVBNM._@",
    "!@#$%^&*()" "[]{}<>+=:;" "~`|\\/\"'?,." "-_0123456 "
};

typedef struct { uint64_t press; bool tap; int x,y; } Input;

static Input input(void)
{
    d3_input in=d3_process_events_and_scan_input();
    const d3_touch *t=&in.touch[0];
    uint64_t buttons=in.pad[0].buttons;
    Input e={buttons&~previous,t->down && !held,t->fingers[0].x,t->fingers[0].y};
    held=t->down;
    previous=buttons;
    reveal=!!(buttons&D3_BUTTON_RB);
    // Debug controls exercise the same touch and button paths. Never log input.
    if (d3_debug_active()) {
        char line[D3_DEBUG_LINE_SIZE]={0};
        if (d3_debug_readline(line,sizeof(line))>0) {
            if (!strcmp(line,"back")) e.press|=D3_BUTTON_B;
            else if (!strcmp(line,"ok")) e.press|=D3_BUTTON_A;
            else if (!strcmp(line,"next")) e.press|=D3_BUTTON_DPAD_DOWN;
            else if (!strcmp(line,"scan")) e.press|=D3_BUTTON_X;
            else if (!strcmp(line,"start")) e.press|=D3_BUTTON_START;
            else if (!strncmp(line,"tap ",4)) {
                char *p;
                long x=strtol(line+4,&p,10);
                if (p!=line+4 && *p==' ') {
                    char *start=p+1;
                    long y=strtol(start,&p,10);
                    if (p!=start && !*p && x>=0 && x<320 && y>=0 && y<240)
                        e=(Input){0,true,x,y};
                }
            }
        }
    }
    return e;
}

static bool back(Input in)
{
    return (in.press&D3_BUTTON_B) || (in.tap && in.y>=202 && in.x<94);
}

bool setup_cancelled(void)
{
    if (!cancel) cancel=back(input());
    return cancel;
}

static void button(int x,int y,int w,int h,const char *s,d3_color color)
{
    int scale=(h>=40 && (int)strlen(s)*12<=w-20) ? 2 : 1;
    d3_fill_rect(BOT,x,y,w,h,color==MINT ? FOCUS : CARD);
    d3_text(BOT,x+(w-(int)strlen(s)*6*scale)/2,y+(h-8*scale)/2,scale,color,s);
}

static void name(unsigned screen, int x, int y, const uint8_t *ssid, int len, int width)
{
    char s[33];
    for (int i=0;i<len;++i) s[i]=ssid[i]<32 || ssid[i]==127 ? '?' : ssid[i];
    s[len]=0;
    uint32_t pixels;
    if (d3_measure_text_utf8(s,1,&pixels,NULL)) {
        int scale=pixels*2<=(unsigned)width ? 2 : 1;
        d3_text_utf8(screen,x,y-6*scale,scale,TEXT,s);
    } else {
        for (int i=0;i<len;++i) if ((uint8_t)s[i]>126) s[i]='?';
        d3_text(screen,x,y-4,1,TEXT,s);
    }
}

static void header(const char *state, d3_color color)
{
    d3_3ds_begin_frame(BG,BG);
    d3_text(TOP,19,16,2,TEXT,"Wi-Fi");
    d3_text(TOP,101,20,1,GRAY,"3DOS  /  SETTINGS");
    int right=380-6*(int)strlen(state);
    d3_fill_circle(TOP,right-11,24,3,color);
    d3_text(TOP,right,20,1,color,state);
    d3_fill_rect(TOP,18,48,364,136,CARD);
    button(8,204,84,30,"B  Back",GRAY);
}

static const char *security(unsigned modes)
{
    return modes==WIFI_OFFER_SAE ? "WPA3" : modes==WIFI_OFFER_PSK ? "WPA2" : "WPA2 / 3";
}

static bool known(const WifiNetwork *n)
{
    return stored==1 && n->ssid_len==saved.ssid_len &&
           (n->modes&(saved.mode==3 ? WIFI_OFFER_SAE : WIFI_OFFER_PSK)) &&
           !memcmp(n->ssid,saved.ssid,n->ssid_len);
}

static void description(const uint8_t *ssid, int len, unsigned ch, unsigned modes)
{
    char text[56];
    snprintf(text,sizeof(text),"%s    2.4 GHz    Channel %u",security(modes),ch);
    d3_text(TOP,34,64,1,MINT,text);
    name(TOP,34,100,ssid,len,332);
}

static void listing(void)
{
    char info[40];
    if (count) {
        WifiNetwork *n=&networks[selected];
        description(n->ssid,n->ssid_len,n->channel,n->modes);
        d3_text(TOP,34,142,1,known(n) ? GOLD : GRAY,known(n) ?
                "Saved network    A  Manage" : "A  Enter password");
    } else {
        d3_text(TOP,34,78,2,TEXT,"No networks found");
        d3_text(TOP,34,124,1,GRAY,"Check the access point and scan again.");
    }
    snprintf(info,sizeof(info),"NETWORKS   %d / %d",count ? selected+1 : 0,count);
    d3_text(BOT,13,13,1,MINT,info);
    if (count>ROWS) {
        button(117,4,45,25,"<",selected>=ROWS ? TEXT : GRAY);
        button(166,4,45,25,">",(selected/ROWS+1)*ROWS<count ? TEXT : GRAY);
    }
    button(224,4,88,25,"X  Scan",MINT);
    int start=selected/ROWS*ROWS;
    for (int row=0;row<ROWS && row+start<count;++row) {
        int i=start+row, y=34+row*33;
        const WifiNetwork *n=&networks[i];
        d3_fill_rect(BOT,8,y,304,30,i==selected ? FOCUS : CARD);
        if (i==selected) d3_fill_rect(BOT,8,y,4,30,MINT);
        name(BOT,20,y+15,n->ssid,n->ssid_len,218);
        d3_text(BOT,252,y+11,1,known(n) ? GOLD : GRAY,known(n) ? "Saved" : security(n->modes));
    }
    if (stored==1) button(188,204,124,30,"Y  Saved network",GOLD);
}

static bool mixed(void);

static void keyboard(void)
{
    char mask[29]={0}, label[42];
    int shown=edit.pass_len>27 ? 27 : edit.pass_len;
    for (int i=0;i<shown;++i) mask[i]=reveal ? edit.pass[edit.pass_len-shown+i] : '*';
    snprintf(label,sizeof(label),"Password   %u / 63       Hold R to show",edit.pass_len);
    d3_text(TOP,34,127,1,GRAY,label);
    d3_text(TOP,34,150,2,GOLD,shown ? mask : "_");
    wipe(mask,sizeof(mask));
    d3_text(BOT,12,10,1,MINT,"PASSWORD");
    if (mixed())
        button(157,2,155,24,edit.mode==3 ? "L  Switch to WPA2" : "L  Switch to WPA3",GOLD);
    for (int i=0;i<40;++i) {
        int x=5+i%10*31, y=29+i/10*33;
        char text[2]={keys[layout][i],0};
        d3_fill_rect(BOT,x,y,29,30,key==i ? MINT : CARD);
        if (text[0]==' ') d3_text(BOT,x+2,y+11,1,key==i ? BG : TEXT,"SPC");
        else d3_text(BOT,x+9,y+7,2,key==i ? BG : TEXT,text);
    }
    button(5,162,75,33,layout==1 ? "Y  abc" : "Y  Shift",layout==1 ? MINT : TEXT);
    button(83,162,61,33,layout==2 ? "abc" : "#+=",layout==2 ? MINT : TEXT);
    button(147,162,85,33,"Space",TEXT);
    button(235,162,79,33,"X  Delete",TEXT);
    button(105,204,207,30,"START  Test and save",valid_profile(&edit) ? MINT : GRAY);
}

static void draw(void)
{
    header("RADIO OFF",GRAY);
    if (page==LIST) listing();
    else {
        WifiProfile *p=(page==SAVED || page==FORGET) ? &saved : &edit;
        description(p->ssid,p->ssid_len,p->channel,p->mode==3 ? WIFI_OFFER_SAE : WIFI_OFFER_PSK);
        if (page==PASSWORD) keyboard();
        else if (page==SAVED) {
            d3_text(TOP,34,144,1,GOLD,"Saved on this SD card");
            button(18,27,284,45,"A  Test connection",MINT);
            button(18,81,284,45,"X  Change password",TEXT);
            button(18,135,284,45,"Y  Forget network",RED);
        } else if (page==FORGET) {
            d3_text(TOP,34,144,1,GOLD,"Remove this network from the SD card?");
            button(18,65,284,52,"A  Forget network",RED);
        } else {
            d3_text(TOP,34,138,2,error ? RED : MINT,error ? "Test failed" : "Connection verified");
            button(18,63,284,52,error ? "A  Try again" : "A  Done",MINT);
        }
    }
    const char *hint=message ? message :
        page==PASSWORD ? "Password is saved in plain text on the SD card." :
        page==LIST ? "2.4 GHz    WPA2 or WPA3 Personal    B  Exit" :
        "B  Back";
    d3_text(TOP,20,207,1,error ? RED : GRAY,hint);
    d3_present();
}

void setup_status(const char *text)
{
    header("TESTING",MINT);
    description(edit.ssid,edit.ssid_len,edit.channel,edit.mode==3 ? WIFI_OFFER_SAE : WIFI_OFFER_PSK);
    d3_text(TOP,34,142,1,GOLD,text);
    d3_text(BOT,20,85,2,TEXT,"Testing connection");
    d3_text(BOT,20,118,1,GRAY,"Wi-Fi turns off after the test.");
    d3_present();
}

void setup_found(const WifiNetwork *n)
{
    for (int i=0;i<count;++i) {
        WifiNetwork *row=&networks[i];
        if (n->modes==row->modes && n->ssid_len==row->ssid_len &&
            !memcmp(n->ssid,row->ssid,n->ssid_len)) {
            if (known(n) && n->channel==saved.channel) *row=*n;
            return;
        }
    }
    if (count<MAX_NETWORKS) networks[count++]=*n;
}

static void scan(void)
{
    unsigned start=d3_time_us();
    count=selected=0;
    page=LIST;
    cancel=error=false;
    message=NULL;
    for (unsigned ch=1;ch<=11;++ch) {
        char info[40];
        header("SCANNING",MINT);
        snprintf(info,sizeof(info),"Channel %u of 11",ch);
        d3_text(TOP,34,73,1,MINT,info);
        d3_text(TOP,34,100,2,TEXT,"Looking for networks");
        d3_fill_rect(TOP,34,144,330,6,BG);
        d3_fill_rect(TOP,34,144,ch*30,6,MINT);
        snprintf(info,sizeof(info),"Networks found   %d",count);
        d3_text(BOT,17,85,2,TEXT,info);
        d3_text(BOT,17,118,1,GRAY,"2.4 GHz    WPA2 / WPA3 Personal");
        d3_present();
        if (setup_cancelled()) break;
        if (setup_scan(ch)<0) {
            if (!cancel) { message="Could not scan all channels. Press X to retry."; error=true; }
            break;
        }
    }
    if (cancel) return;
    for (int i=0;i<count;++i) if (known(&networks[i])) { selected=i; break; }
    if (stored<0) { message="Cannot read Wi-Fi settings. Check the SD card."; error=true; }
    printf("WiFi list count=%d saved=%d ms=%u\n",count,stored,(unsigned)(d3_time_us()-start)/1000);
}

static void clear_credentials(void)
{
    wipe(&saved,sizeof(saved));
    wipe(&edit,sizeof(edit));
}

static void to_list(void)
{
    wipe(&edit,sizeof(edit));
    error=cancel=false;
    message=NULL;
    page=LIST;
    d3_debug_log("WiFi networks\n");
}

static void open_saved(void)
{
    if (stored!=1) return;
    page=SAVED;
    error=false;
    message=NULL;
    d3_debug_log("WiFi saved profile\n");
}

static void choose(bool old)
{
    wipe(&edit,sizeof(edit));
    if (old) {
        edit=saved;
        for (int i=0;i<count;++i) if (known(&networks[i])) {
            selected=i;
            edit.channel=networks[i].channel;
            break;
        }
    } else {
        const WifiNetwork *n=&networks[selected];
        memcpy(edit.ssid,n->ssid,n->ssid_len);
        edit.ssid_len=n->ssid_len;
        edit.channel=n->channel;
        edit.mode=n->modes&WIFI_OFFER_SAE ? WIFI_PERSONAL_3 : WIFI_PERSONAL_2;
    }
}

static void enter_password(void)
{
    wipe(edit.pass,sizeof(edit.pass));
    edit.pass_len=0;
    layout=key=0;
    page=PASSWORD;
    message=stored==1 ? "Replaces the saved network. Password stored on SD as text." : NULL;
    error=false;
    d3_debug_log("WiFi password\n");
}

static void test_network(void)
{
    if (!valid_profile(&edit)) {
        error=true;
        message=edit.mode==2 ? "Enter 8 to 63 characters." : "Enter 1 to 63 characters.";
        return;
    }
    error=true;
    page=RESULT;
    cancel=false;
    setup_status("Preparing connection");
    uint8_t seed[64];
    if (stored<0) message="Cannot safely update this profile. Check the SD card.";
    else if (!next_seed(seed)) message="Check the SD card and /3dos/__sys/wifi.seed.";
    else {
        int rc=setup_test(&edit,seed);
        if (cancel) { wipe(seed,sizeof(seed)); to_list(); return; }
        if (rc<0) message="Check the password and network, then retry.";
        else if (memcmp(&edit,&saved,sizeof(edit)) && !write_profile(&edit))
            message="Connected, but could not save to the SD card.";
        else {
            saved=edit;
            stored=1;
            message="IPv4 address received. Network saved on SD.";
            error=false;
        }
    }
    wipe(seed,sizeof(seed));
    wipe(edit.pass,sizeof(edit.pass));
    edit.pass_len=0;
    d3_debug_log(error ? "WiFi test failed\n" : "WiFi test passed and saved\n");
}

static void list_input(Input e)
{
    if ((e.press&D3_BUTTON_X) || (e.tap && e.x>=224 && e.y<30)) {
        scan();
        return;
    }
    if ((e.press&D3_BUTTON_Y) || (e.tap && e.x>=188 && e.y>=204)) {
        open_saved();
        return;
    }
    if (!count) return;
    if (e.press&D3_BUTTON_DPAD_DOWN) selected=(selected+1)%count;
    if (e.press&D3_BUTTON_DPAD_UP) selected=(selected+count-1)%count;
    if ((e.press&D3_BUTTON_DPAD_RIGHT) || (e.tap && e.y<30 && e.x>=166 && e.x<211)) {
        if ((selected/ROWS+1)*ROWS<count) selected=selected+ROWS<count ? selected+ROWS : count-1;
    }
    if ((e.press&D3_BUTTON_DPAD_LEFT) || (e.tap && e.y<30 && e.x>=117 && e.x<162)) {
        if (selected>=ROWS) selected-=ROWS;
    }
    bool open=e.press&D3_BUTTON_A;
    if (e.tap && e.x>=8 && e.x<312 && e.y>=34 && e.y<34+ROWS*33) {
        int i=selected/ROWS*ROWS+(e.y-34)/33;
        if (i>=count) return;
        selected=i;
        open=true;
    }
    if (open) {
        if (known(&networks[selected])) open_saved();
        else { choose(false); enter_password(); }
    }
}

static bool mixed(void)
{
    const WifiNetwork *n=&networks[selected];
    return count && n->modes==(WIFI_OFFER_PSK|WIFI_OFFER_SAE) &&
           n->ssid_len==edit.ssid_len && !memcmp(n->ssid,edit.ssid,n->ssid_len);
}

static void password_input(Input e)
{
    if (e.press&D3_BUTTON_DPAD_RIGHT) key=key/10*10+(key+1)%10;
    if (e.press&D3_BUTTON_DPAD_LEFT) key=key/10*10+(key+9)%10;
    if (e.press&D3_BUTTON_DPAD_DOWN) key=(key+10)%40;
    if (e.press&D3_BUTTON_DPAD_UP) key=(key+30)%40;
    bool action=e.tap && e.y>=162 && e.y<196;
    char letter=0;
    if (e.press&D3_BUTTON_A) letter=keys[layout][key];
    if (e.tap && e.x>=5 && e.x<315 && e.y>=29 && e.y<161) {
        key=(e.y-29)/33*10+(e.x-5)/31;
        letter=keys[layout][key];
    }
    if ((e.press&D3_BUTTON_Y) || (action && e.x<82)) layout=layout==1 ? 0 : 1;
    if ((e.press&D3_BUTTON_BACK) || (action && e.x>=82 && e.x<146)) layout=layout==2 ? 0 : 2;
    if ((e.press&D3_BUTTON_LB) || (e.tap && e.y<26 && e.x>=157))
        if (mixed()) edit.mode=edit.mode==3 ? 2 : 3;
    if (action && e.x>=146 && e.x<234) letter=' ';
    if ((e.press&D3_BUTTON_X) || (action && e.x>=234)) {
        if (edit.pass_len) edit.pass[--edit.pass_len]=0;
        error=false;
    }
    if (letter && edit.pass_len<63) {
        edit.pass[edit.pass_len++]=(uint8_t)letter;
        error=false;
    }
    if (!error) message=stored==1 ? "Replaces the saved network. Password stored on SD as text." : NULL;
    if ((e.press&D3_BUTTON_START) || (e.tap && e.x>=105 && e.y>=204)) test_network();
}

static void manage(Input e)
{
    bool touch=e.tap && e.x>=18 && e.x<302;
    bool ok=e.press&D3_BUTTON_A;
    if (page==SAVED) {
        if (ok || (touch && e.y>=27 && e.y<72)) {
            choose(true);
            test_network();
        } else if ((e.press&D3_BUTTON_X) || (touch && e.y>=81 && e.y<126)) {
            choose(true);
            enter_password();
        } else if ((e.press&D3_BUTTON_Y) || (touch && e.y>=135 && e.y<180)) {
            page=FORGET;
            d3_debug_log("WiFi confirm forget\n");
        }
    } else if (page==FORGET && (ok || (touch && e.y>=65 && e.y<117))) {
        if (write_profile(NULL)) {
            clear_credentials();
            stored=0;
            to_list();
            message="Saved network removed.";
            d3_debug_log("WiFi profile removed\n");
        } else {
            error=true;
            message="Cannot remove the profile. Check the SD card.";
        }
    } else if (page==RESULT && (ok || (touch && e.y>=63 && e.y<115))) {
        if (error) enter_password();
        else to_list();
    }
}

int main(void)
{
    if (d3_atexit(clear_credentials)) return 1;
    d3_debug_log("WiFi settings\n");
    stored=read_profile(&saved);
    (void)input();
    scan();
    while (!cancel) {
        draw();
        Input e=input();
        if (back(e)) {
            if (page==LIST) break;
            if (page==FORGET) open_saved();
            else to_list();
        } else if (page==LIST) list_input(e);
        else if (page==PASSWORD) password_input(e);
        else manage(e);
    }
    d3_debug_log("WiFi settings closed\n");
    return 0;
}
