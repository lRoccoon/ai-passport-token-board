// Compile the production startup and TX paths against deterministic IDF stubs.
#include "board.h"
#include "ble.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_NVS_NO_FREE_PAGES, ESP_ERR_NVS_NEW_VERSION_FOUND, IO_ERROR };
static int starts, ensure_error, infer_error, advertised;
static int inbox, connection=-1, last_len;
static uint32_t current, generation;
static bool subscribed, synced;
static uint8_t addr_type;
static char last[192];
static struct { void (*sync_cb)(void); void (*reset_cb)(int); } ble_hs_cfg;
static void on_reset(int reason) { (void)reason; synced=false; }
#define nimble_port_init() (starts++,ESP_OK)
#define xMessageBufferCreate(n) 1
#define ble_svc_gap_init() ((void)0)
#define ble_svc_gatt_init() ((void)0)
#define ble_svc_gap_device_name_set(name) 0
#define ble_gatts_count_cfg(s) 0
#define ble_gatts_add_svcs(s) 0
#define pdPASS 1
#define xTaskCreate(...) pdPASS
#define ble_hs_util_ensure_addr(random) (assert(!(random)),ensure_error)
#define ble_hs_id_infer_auto(privacy,out) (assert(!(privacy)),*(out)=1,infer_error)
static void advertise(void) { assert(synced && addr_type==1); advertised++; }

#define portENTER_CRITICAL(lock) ((void)0)
#define portEXIT_CRITICAL(lock) ((void)0)
#define ble_att_mtu(c) 23
static char tx[256];
static size_t used;
struct os_mbuf { int size; };
static struct os_mbuf *ble_hs_mbuf_from_flat(const char *buf,int n)
{
    static struct os_mbuf om;
    assert(n>0 && n<=20 && used+n<sizeof tx);
    memcpy(tx+used,buf,n);
    om.size=n;
    return &om;
}
#define ble_gatts_notify_custom(c,h,om) (used+=(om)->size,tx[used]=0,0)
static int diagnostics;
#define puts(message) (diagnostics++)
#include "ble_board.inc"
#undef puts

static uint32_t now;
static int lcd, usb_sync;
int64_t board_time(void) { return (int64_t)now*1000; }
bool usb_connected(void) { return false; }
bool board_ble_connected(void) { return connection>=0; }
void battery(dash_state_t *s) { s->percent=80; }
void screen_show(int level) { lcd=level; }
void render(const dash_state_t *s,const controls_t *c,unsigned age)
{
    (void)s; (void)c; (void)age;
    assert(controls.level!=3);
}
void write_usb(const char *buf,int n) { assert(n==5 && !memcmp(buf,"SYNC\n",5)); usb_sync++; }
static void sample(int mv,unsigned delay)
{
    now+=delay;
    console_action(keys(&controls,mv,now),false);
}
static void tap(void)
{
    sample(500,100); sample(500,40);
    sample(2000,60); sample(2000,40);
}

int main(int argc,char **argv)
{
    if (argc==1) {
        board_ble_start();
        ensure_error=1;
        ble_hs_cfg.sync_cb();
        assert(!synced && !advertised);
        ensure_error=0;
        infer_error=1;
        ble_hs_cfg.sync_cb();
        assert(!synced && !advertised);
        assert(diagnostics==2);
        infer_error=0;
    } else assert(argc==2 && !strcmp(argv[1],"cycle"));
    board_ble_start();
    ble_hs_cfg.sync_cb();
    assert(synced && advertised==1);
    dash_cache_t rtc={0};
    controls_init(&controls,0);
    console_start(&rtc,true);
    connection=0;
    subscribed=true;
    generation=1;
    // Only a complete five-byte SYNC may cross the session boundary.
    write_ble("SYNC\n",4);
    assert(!used);
    write_ble("SYNC\n!",5);
    assert(used==5 && !memcmp(tx,"SYNC\n",5));
    used=0;
    write_ble("SYNC FORCE\n!",12);
    write_ble("SYNC FORCE!",11);
    assert(!used);
    write_ble("SYNC FORCE\n",11);
    assert(used==11);
    current=generation;
    used=0;
    tap(); tap();
    assert(lcd==2);
    sample(2000,60000);
    assert(lcd==3);
    tap();
    assert(lcd==2 && !strcmp(tx,"SYNC\n"));
    used=0;
    tap();
    assert(lcd==0);
    sample(2000,60000);
    assert(lcd==3);
    int ch;
    while ((ch=getchar())!=EOF) feed(BLE,(unsigned char)ch);
    dash_state_t saved;
    assert(lcd==3 && dash_restore(&rtc,&saved) && saved.ts);
    tap();
    assert(lcd==0 && usb_sync==3 && !controls.page);
    tap();
    assert(lcd==1 && !strcmp(tx,"ACK seq=1 page=0 bat=80%\nSYNC\n"));
    if (argc==2) fputs(tx,stdout);
    else puts("C11 address gating, bounded SYNC, AUTO/manual wake + silent ACK passed");
}
