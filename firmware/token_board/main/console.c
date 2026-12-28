#include "board.h"
#include "ble.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
static dash_state_t state={.percent=-1,.mv=-1};
controls_t controls;
static bool live, lcd;
static dash_cache_t *cache;
static uint32_t seq;
static int64_t received;
static unsigned age(void)
{
    return (unsigned)((board_time()-received)/1000000);
}

static void send_line(enum transport source,const char *format,...)
{
    char buf[192];
    va_list ap;
    va_start(ap,format);
    int n=vsnprintf(buf,sizeof buf,format,ap);
    va_end(ap);
    if (n>0 && n<(int)sizeof buf) (source==USB?write_usb:write_ble)(buf,n);
}

static void draw(void)
{
    static bool off;
    if (controls.level==3) {
        if (lcd && !off) screen_show(3);
        off=true;
        return;
    }
    off=false;
    unsigned elapsed=age();
    dash_tick(&state,live?elapsed:0);
    if (lcd) {
        render(&state,&controls,live?elapsed:UINT32_MAX);
        screen_show(controls.level);
    }
}

static void command(enum transport source,const char *line)
{
    dash_state_t next;
    controls.now=board_time()/1000;
    if (dash_parse_line(line,&next)) {
        bool ok=false;
        for (int i=0;i<4;i++) ok|=next.r[i].ok;
        if (ok && next.ts>state.ts) {
            state=next;
            controls.source=source==BLE?"BLE":"USB";
            controls.src_error=false;
            received=board_time();
            live=true;
            battery(&state);
            dash_save(cache,&state);
            if (controls.syncing) {
                char msg[16];
                snprintf(msg,sizeof msg,"OK %s",state.clock);
                toast(&controls,msg);
            }
            controls.syncing=false;
        } else if (!ok && next.ts>=state.ts) {
            controls.src_error=true;
            controls.syncing=false;
            toast(&controls,"SRC ERR");
        } else if (controls.syncing) {
            // A queued force can follow a cached reply. Keep waiting for fresh data.
            toast(&controls,"CACHED");
        }
        draw();
        send_line(source,"ACK seq=%u page=%d bat=%d%%\n",(unsigned)++seq,controls.page,state.percent);
        return;
    }
    if (!strncmp(line,"PAGE ",5) && line[5]>='0' && line[5]<='4' && !line[6]) {
        controls.page=line[5]-'0';
        draw();
    } else if (!strncmp(line,"BRIGHT ",7) && line[7]>='0' && line[7]<='3' && !line[8]) {
        brightness(&controls,line[7]-'0',board_time()/1000);
        draw();
    } else if (!strcmp(line,"AUTODIM 0") || !strcmp(line,"AUTODIM 1")) {
        controls.prefs.hold=line[8]=='0';
        controls.usb_override=controls.usb_host && controls.prefs.usb_hold && !controls.prefs.hold;
        controls.last_key=board_time()/1000;
        draw();
    } else if (!strcmp(line,"HELP")) {
        send_line(source,"DASH3 {json} | PING | STATUS | PAGE 0..4 | BRIGHT 0..3 | AUTODIM 0..1 | HELP\n");
        return;
    } else if (strcmp(line,"PING") && strcmp(line,"STATUS")) {
        send_line(source,"ERR frame\n");
        return;
    }
    send_line(source,"PONG fw=token_board_v3 proto=3 usb=%d usb_hold=%d page=%d bat=%d%% mv=%d synced=%d age_s=%d ble=%d autodim=%d screen=%d\n",
              controls.usb_host,controls.prefs.usb_hold,controls.page,state.percent,state.mv,live,live?(int)age():-1,
              board_ble_connected(),idle_limit(&controls)!=0,controls.level!=3);
}

typedef struct {
    char line[DASH_MAX];
    size_t n;
    bool drop,cr;
} input_t;
static input_t inputs[2];

void reset_ble_line(void) { inputs[BLE]=(input_t){0}; }

void feed(enum transport source,unsigned char ch)
{
    input_t *p=&inputs[source];
    if (ch=='\n') {
        p->line[p->n]=0;
        if (p->drop) send_line(source,"ERR frame\n");
        else if (p->n) command(source,p->line);
        p->n=0;
        p->drop=p->cr=false;
    } else if (p->cr || p->n>=sizeof p->line-1) p->drop=true;
    else if (ch=='\r') p->cr=true;
    else if (ch<32 || ch>126) p->drop=true;
    else p->line[p->n++]=ch;
}

static void sync_request(void)
{
    send_line(USB,"SYNC\n");
    send_line(BLE,"SYNC\n");
}

void console_start(dash_cache_t *rtc, bool enabled)
{
    if (controls.nvs_error) toast(&controls,"NVS ERR");
    cache=rtc;
    lcd=enabled;
    dash_restore(cache,&state);
    live=false;
    battery(&state);
    draw();
    sync_request();
}

void console_action(enum action act, bool refresh)
{
    controls.now=board_time()/1000;
    if (act==FORCE) {
        controls.toast[0]=0;
        controls.syncing=board_ble_connected() || usb_connected();
        if (controls.syncing) {
            controls.requested=controls.now;
            send_line(USB,"SYNC FORCE\n");
            send_line(BLE,"SYNC FORCE\n");
        } else toast(&controls,"OFFLINE");
    }
    if (controls.syncing && controls.now-controls.requested>=45000) {
        controls.syncing=false;
        toast(&controls,"TIMEOUT");
        refresh=true;
    }
    if (refresh) battery(&state);
    if (refresh || act!=IDLE) draw();
    if (act==SYNC) sync_request();
}
