#include "board.h"
#include "ble.h"
#include "esp_attr.h"
#include "nvs_flash.h"
#include "esp_timer.h"
#include "driver/usb_serial_jtag.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static RTC_NOINIT_ATTR dash_cache_t cache;

int64_t board_time(void) { return esp_timer_get_time(); }

bool usb_connected(void) { return usb_serial_jtag_is_connected(); }

void write_usb(const char *buf,int n)
{
    usb_serial_jtag_write_bytes(buf,n,pdMS_TO_TICKS(50));
}

void app_main(void)
{
    usb_serial_jtag_driver_config_t usb={.rx_buffer_size=2048,.tx_buffer_size=1024};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    controls_init(&controls,board_time()/1000);
    prefs_init(&controls,nvs_flash_init()==ESP_OK);
    board_init();
    console_start(&cache,screen_start());
    board_ble_start();
    uint32_t refresh=0;
    bool connected=false;
    bool ready=false;
    for (;;) {
        unsigned char buf[128];
        int count=usb_serial_jtag_read_bytes(buf,sizeof buf,pdMS_TO_TICKS(controls.level==3?50:20));
        for (int i=0;i<count;i++) feed(USB,buf[i]);
        board_ble_poll();
        uint32_t now=esp_timer_get_time()/1000;
        int mv=button_mv();
        enum view previous=controls.view;
        if (mv>=RELEASE_MV && mv<=3600) ready=true;
        enum action cable=usb_update(&controls,usb_connected(),now);
        enum action act=keys(&controls,ready?mv:-1,now);
        if (act==IDLE || (act==DRAW && cable==SYNC)) act=cable;
        prefs_save(&controls,act==SLEEP || (previous==SETTINGS && controls.view==BROWSE));
        if (act==SLEEP) {
            sleep_board();
            controls.key.blocked=true;
            toast(&controls,"SLEEP CANCELLED");
            act=DRAW;
        }
        bool poll=now-refresh>=1000;
        if (poll) refresh=now;
        bool link=board_ble_connected();
        if (link!=connected && act==IDLE) act=DRAW;
        connected=link;
        console_action(act,poll && controls.level!=3);
    }
}
