#include "board.h"
#include "ble.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static char usb[256],ble[256];
static dash_state_t displayed;
static int draws,shows,level;
static int64_t now;
int64_t board_time(void) { return now; }
bool usb_connected(void) { return false; }
static bool connected=true;
bool board_ble_connected(void) { return connected; }
void battery(dash_state_t *s) { s->percent=80; s->mv=3990; }
void write_usb(const char *buf,int n) { assert(!usb[0]); memcpy(usb,buf,n+1); }
void write_ble(const char *buf,int n) { assert(!ble[0]); memcpy(ble,buf,n+1); }
void render(const dash_state_t *s,const controls_t *c,unsigned age)
{
    assert(c==&controls);
    if (age!=UINT32_MAX) assert(s->ts);
    displayed=*s;
    draws++;
}
void screen_show(int v) { shows++; level=v; }
static void send(enum transport src,const char *s)
{
    while (*s) feed(src,*s++);
}
int main(void)
{
    dash_cache_t rtc={0};
    controls_init(&controls,0);
    console_start(&rtc,true);
    assert(!strcmp(usb,"SYNC\n") && !strcmp(usb,ble));
    usb[0]=ble[0]=0;
    send(BLE,"AUTODIM 0\n");
    assert(!usb[0] && strstr(ble,"ble=1 autodim=0 screen=1"));
    ble[0]=0;
    send(USB,"AUTODIM 1\n");
    assert(!ble[0] && strstr(usb,"autodim=1"));
    usb[0]=0;
    send(BLE,"PI");
    send(USB,"PA");
    reset_ble_line();
    send(BLE,"NG\n");
    assert(!strcmp(ble,"ERR frame\n"));
    ble[0]=0;
    send(USB,"GE 2\n");
    assert(strstr(usb,"page=2") && !ble[0]);
    usb[0]=0;
    now=60000000;
    console_action(keys(&controls,2000,60000),false);
    assert(level==3);
    int a=draws,b=shows;
    char frame[DASH_MAX];
    assert(fgets(frame,sizeof frame,stdin));
    for (size_t i=0;i<strlen(frame);i++) {
        feed(BLE,frame[i]);
        feed(USB,frame[i]);
    }
    assert(!usb[0] && !ble[0]);
    send(BLE,"\r\n");
    assert(!usb[0] && !strcmp(ble,"ACK seq=1 page=2 bat=80%\n"));
    send(USB,"\n");
    assert(!strcmp(usb,"ACK seq=2 page=2 bat=80%\n"));
    dash_state_t saved;
    assert(dash_restore(&rtc,&saved) && saved.ts==1769481000 && saved.r[3].ok);
    usb[0]=ble[0]=0;
    send(BLE,"STATUS\n");
    assert(strstr(ble,"synced=1 age_s=0 ble=1 autodim=1 screen=0") && !usb[0]);
    ble[0]=0;
    console_action(IDLE,true);
    assert(draws==a && shows==b);
    keys(&controls,0,61000);
    console_action(keys(&controls,0,61050),false);
    assert(level==0 && draws==a+1 && shows==b+1 && controls.page==2);
    assert(!strcmp(usb,"SYNC\n") && !strcmp(usb,ble));
    assert(displayed.ts==saved.ts && !strcmp(displayed.r[0].title,"ORBIT"));
    // Remote off during a physical press must not advance level 3 to 4,
    // change page on release or trigger a long press while already off.
    keys(&controls,2000,61100);
    keys(&controls,2000,61150);
    for (int i=0;i<6;i++) {
        unsigned t=62000+i*3000;
        int mv=(int[]){500,0,200}[i%3];
        usb[0]=ble[0]=0;
        send(USB,"BRIGHT 2\n");
        assert(level==2);
        keys(&controls,mv,t);
        assert(keys(&controls,mv,t+50)==IDLE);
        send(BLE,"BRIGHT 3\n");
        assert(level==3 && strstr(ble,"screen=0"));
        if (i>=3) {
            t+=1500;
            assert(keys(&controls,mv,t)==IDLE);
        }
        assert(keys(&controls,2000,t+100)==IDLE);
        assert(keys(&controls,2000,t+150)==IDLE && controls.level==3);
        assert(controls.page==2 && !controls.prefs.hold);
        usb[0]=ble[0]=0;
        keys(&controls,mv,t+200);
        console_action(keys(&controls,mv,t+250),false);
        assert(level==2 && !strcmp(usb,"SYNC\n") && !strcmp(usb,ble));
        keys(&controls,2000,t+300);
        assert(keys(&controls,2000,t+350)==IDLE);
    }
    usb[0]=ble[0]=0;
    now=100000000;
    console_action(FORCE,false);
    assert(controls.syncing && !strcmp(usb,"SYNC FORCE\n") && !strcmp(ble,usb));
    usb[0]=ble[0]=0;
    send(USB,frame); send(USB,"\n");
    assert(!strncmp(usb,"ACK",3) && !strcmp(controls.toast,"CACHED"));
    usb[0]=0;
    send(USB,"STATUS\n");
    assert(strstr(usb,"age_s=40") && !strcmp(controls.source,"BLE"));
    usb[0]=0;
    send(USB,"DASH3 {\"t\":1,\"tz\":0,\"cards\":[[true,\"generic\",\"X\",\"\",[],null,[\"FEE\",3]]]}\n");
    assert(!strncmp(usb,"ACK",3) && rtc.data.ts==saved.ts && controls.syncing);
    now=145000000;
    console_action(IDLE,false);
    assert(!controls.syncing && !strcmp(controls.toast,"TIMEOUT"));
    usb[0]=0;
    send(USB,"DASH3 {\"t\":1798449999,\"tz\":0,\"cards\":[[false,\"generic\",\"X\",\"\",[],null,null]]}\n");
    assert(controls.src_error && !strcmp(controls.toast,"SRC ERR") && rtc.data.ts==saved.ts);
    connected=false;
    console_action(FORCE,false);
    assert(!controls.syncing && !strcmp(controls.toast,"OFFLINE") && !strcmp(controls.source,"BLE"));
    connected=true;
    usb[0]=0;
    console_action(FORCE,false);
    usb[0]=ble[0]=0;
    send(USB,"DASH3 {\"t\":1798450000,\"tz\":0,\"cards\":[[true,\"generic\",\"LIVE\",\"\",[],null,[\"FEE\",3]]]}\n");
    assert(!controls.src_error && !controls.syncing && !strncmp(controls.toast,"OK ",3));
    assert(!strcmp(controls.source,"USB") && rtc.data.ts==1798450000);
    usb[0]=0;
    usb_update(&controls,true,146000);
    usb_update(&controls,true,146250);
    send(USB,"STATUS\n");
    assert(strstr(usb,"usb=1 usb_hold=1") && strstr(usb,"autodim=0"));
    usb[0]=0;
    send(USB,"AUTODIM 1\n");
    assert(strstr(usb,"autodim=1") && controls.usb_override);
    usb_update(&controls,false,147000);
    usb_update(&controls,false,147250);
    assert(!controls.usb_override && idle_limit(&controls)==60000);
    assert(displayed.ts==1798450000 && !strcmp(displayed.r[0].title,"LIVE"));
    assert(dash_restore(&rtc,&saved) && saved.ts==displayed.ts && !strcmp(saved.r[0].title,"LIVE"));
    usb[0]=ble[0]=0;
    controls_init(&controls,0);
    console_start(&rtc,true);
    assert(displayed.ts==1798450000 && !strcmp(displayed.r[0].title,"LIVE"));
    puts("Historical demo replaced by live data, display and RTC resume passed");
    puts("Strict freshness, cached/old/failed frames, force/timeout/offline/success passed");
    puts("C11 BRIGHT 3 during OK/UP/DOWN press preserves page and command brightness");
    puts("C11 interleaved BLE/USB, reconnect, silent DASH ACK + RTC, wake dual SYNC passed");
}
