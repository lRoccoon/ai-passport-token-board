#include "ble.h"
#include "board.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"

#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#define NAME "TokenBoard"
// f0707b0x-4b41-4e42-a401-546f6b656e42 in ATT byte order
#define BOARD_UUID(x) BLE_UUID128_INIT(0x42,0x6e,0x65,0x6b,0x6f,0x54,0x01,0xa4, \
                                       0x42,0x4e,0x41,0x4b,x,0x7b,0x70,0xf0)
static const ble_uuid128_t service=BOARD_UUID(0), rx=BOARD_UUID(1), tx=BOARD_UUID(2);
static uint16_t tx_handle;
static uint8_t addr_type;
static atomic_int connection=-1;
static atomic_bool subscribed, stopping, synced;
static atomic_uint generation;
static MessageBufferHandle_t inbox;
static portMUX_TYPE lock=portMUX_INITIALIZER_UNLOCKED;
static char last[192];
static int last_len;

typedef struct {
    uint32_t session;
    uint8_t dropped;
    uint8_t data[180];
} fragment_t;

static int receive(uint16_t conn,uint16_t attr,struct ble_gatt_access_ctxt *ctxt,void *arg)
{
    // Single NimBLE writer. Enqueue the entire ATT write or reject it.
    static uint32_t lost_session;
    fragment_t f;
    int n=OS_MBUF_PKTLEN(ctxt->om);
    if (!n) return 0;
    f.session=atomic_load(&generation);
    f.dropped=lost_session==f.session;
    if (n>(int)sizeof f.data || os_mbuf_copydata(ctxt->om,0,n,f.data) ||
        !xMessageBufferSend(inbox,&f,offsetof(fragment_t,data)+n,0)) {
        lost_session=f.session;
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    lost_session=0;
    return 0;
}

static int read_tx(uint16_t conn,uint16_t attr,struct ble_gatt_access_ctxt *ctxt,void *arg)
{
    char buf[sizeof last];
    portENTER_CRITICAL(&lock);
    int n=last_len;
    memcpy(buf,last,n);
    portEXIT_CRITICAL(&lock);
    return os_mbuf_append(ctxt->om,buf,n) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

static const struct ble_gatt_chr_def characteristics[]={
    {.uuid=&rx.u,.access_cb=receive,.flags=BLE_GATT_CHR_F_WRITE|BLE_GATT_CHR_F_WRITE_NO_RSP},
    {.uuid=&tx.u,.access_cb=read_tx,.val_handle=&tx_handle,
     .flags=BLE_GATT_CHR_F_NOTIFY|BLE_GATT_CHR_F_READ},
    {0}
};
static const struct ble_gatt_svc_def services[]={
    {.type=BLE_GATT_SVC_TYPE_PRIMARY,.uuid=&service.u,.characteristics=characteristics},
    {0}
};

static void advertise(void);
static void disconnected(void)
{
    subscribed=false;
    connection=-1;
    generation++;
    portENTER_CRITICAL(&lock);
    last_len=0;
    portEXIT_CRITICAL(&lock);
}
static int gap_event(struct ble_gap_event *e,void *arg)
{
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status) {
            advertise();
            break;
        }
        generation++;
        connection=e->connect.conn_handle;
        if (stopping) {
            ble_gap_terminate(connection,BLE_ERR_REM_USER_CONN_TERM);
            break;
        }
        struct ble_gap_upd_params p={
            .itvl_min=80,.itvl_max=160,.latency=4,.supervision_timeout=600
        };
        ble_gap_update_params(connection,&p);
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        disconnected();
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (e->subscribe.attr_handle==tx_handle) subscribed=e->subscribe.cur_notify;
        break;
    }
    return 0;
}
static void advertise(void)
{
    if (stopping || !synced || connection>=0) return;
    struct ble_hs_adv_fields adv={
        .flags=BLE_HS_ADV_F_DISC_GEN|BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128=&service,.num_uuids128=1,.uuids128_is_complete=1
    };
    struct ble_hs_adv_fields rsp={
        .name=(const uint8_t *)NAME,.name_len=sizeof(NAME)-1,.name_is_complete=1
    };
    struct ble_gap_adv_params params={
        .conn_mode=BLE_GAP_CONN_MODE_UND,.disc_mode=BLE_GAP_DISC_MODE_GEN,
        .itvl_min=320,.itvl_max=480
    };
    if (ble_gap_adv_set_fields(&adv) || ble_gap_adv_rsp_set_fields(&rsp) ||
        ble_gap_adv_start(addr_type,NULL,BLE_HS_FOREVER,&params,gap_event,NULL))
        puts("BLE advertising failed");
}
static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0,&addr_type)) {
        synced=false;
        puts("BLE address unavailable");
        return;
    }
    synced=true;
    advertise();
}
static void on_reset(int reason)
{
    synced=false;
    disconnected();
}
static void host(void *arg)
{
    nimble_port_run();
    vTaskDelete(NULL);
}

void board_ble_start(void)
{
    inbox=xMessageBufferCreate(3072);
    if (!inbox) {
        puts("BLE buffer unavailable");
        return;
    }
    if (nimble_port_init()!=ESP_OK) {
        puts("BLE initialization failed");
        return;
    }
    ble_hs_cfg.sync_cb=on_sync;
    ble_hs_cfg.reset_cb=on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_svc_gap_device_name_set(NAME) || ble_gatts_count_cfg(services) ||
        ble_gatts_add_svcs(services) || xTaskCreate(host,"nimble",5120,NULL,5,NULL)!=pdPASS)
        puts("BLE service failed");
}

bool board_ble_connected(void) { return connection>=0; }

// Main task only. Never join the tail of one connection to another.
static uint32_t current;
void board_ble_poll(void)
{
    fragment_t f;
    for (int i=0;inbox && i<32;i++) {
        size_t n=xMessageBufferReceive(inbox,&f,sizeof f,0);
        if (!n) break;
        if (f.session!=generation) continue;
        if (current!=f.session) {
            reset_ble_line();
            current=f.session;
        }
        if (f.dropped) feed(BLE,0);
        size_t length=n - offsetof(fragment_t,data);
        for (size_t j=0;j<length;j++) {
            if (current!=generation) break;
            feed(BLE,f.data[j]);
        }
    }
}
void write_ble(const char *buf,int n)
{
    uint32_t session=generation;
    int conn=connection;
    if (conn<0 || n<=0 || n>(int)sizeof last) return;
    if (current!=session && !(n==5 && memcmp(buf,"SYNC\n",5)==0) &&
        !(n==11 && !memcmp(buf,"SYNC FORCE\n",11))) return;
    portENTER_CRITICAL(&lock);
    if (session==generation) {
        memcpy(last,buf,n);
        last_len=n;
    }
    portEXIT_CRITICAL(&lock);
    if (!subscribed || session!=generation) return;
    int chunk=(int)ble_att_mtu(conn)-3;
    for (int i=0;chunk>0 && i<n && session==generation;i+=chunk) {
        struct os_mbuf *om=ble_hs_mbuf_from_flat(buf+i,n-i<chunk?n-i:chunk);
        if (!om || ble_gatts_notify_custom(conn,tx_handle,om)) break;
    }
}
void board_ble_stop(void)
{
    stopping=true;
    if (!synced) return;
    ble_gap_adv_stop();
    if (connection>=0) ble_gap_terminate(connection,BLE_ERR_REM_USER_CONN_TERM);
    for (int i=0;i<50 && connection>=0;i++) vTaskDelay(pdMS_TO_TICKS(10));
}
