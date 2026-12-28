#include "ui.h"
#include <stddef.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "nvs.h"
#endif

#define ITEM(field,max) {#field,offsetof(prefs_t,field),max}
static const struct { const char *key; size_t offset; uint8_t limit; } items[]={
    ITEM(left,1), ITEM(window,2), ITEM(sync_time,2), ITEM(light,1),
    ITEM(timeout,2), ITEM(hold,1), ITEM(brightness,2), ITEM(usb_hold,1)
};
static nvs_handle_t store;
static prefs_t saved, pending;
static uint32_t changed;
static bool available;

void prefs_init(controls_t *c,bool ready)
{
    available=ready && nvs_open("board_ui",NVS_READWRITE,&store)==ESP_OK;
    c->nvs_error=!available;
    if (!available) return;
    for (size_t i=0;i<sizeof items/sizeof *items;i++) {
        uint8_t v;
        esp_err_t e=nvs_get_u8(store,items[i].key,&v);
        if (e==ESP_ERR_NVS_NOT_FOUND) continue;
        if (e!=ESP_OK || v>items[i].limit) c->nvs_error=true;
        else ((uint8_t *)&c->prefs)[items[i].offset]=v;
    }
    c->level=c->prefs.brightness;
    saved=pending=c->prefs;
}

void prefs_save(controls_t *c,bool flush)
{
    if (!available) return;
    if (memcmp(&pending,&c->prefs,sizeof pending)) {
        pending=c->prefs;
        changed=c->now;
    }
    if ((!flush && c->now-changed<1500) || !memcmp(&saved,&pending,sizeof saved)) return;
    for (size_t i=0;i<sizeof items/sizeof *items;i++) {
        size_t off=items[i].offset;
        uint8_t v=((uint8_t *)&pending)[off];
        if (v!=((uint8_t *)&saved)[off] && nvs_set_u8(store,items[i].key,v)!=ESP_OK)
            goto failed;
    }
    if (nvs_commit(store)!=ESP_OK) goto failed;
    saved=pending;
    return;
failed:
    available=false;
    c->nvs_error=true;
    toast(c,"NVS ERR");
}
