#include "ui.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef int esp_err_t, nvs_handle_t;
enum { ESP_OK, NVS_READWRITE, ESP_ERR_NVS_NOT_FOUND };
static int writes, commits, failure;
static uint8_t light=1, usb=1;
static int nvs_open(const char *name,int mode,int *handle)
{
    assert(!strcmp(name,"board_ui") && mode==NVS_READWRITE);
    *handle=1;
    return failure;
}
static int nvs_get_u8(int h,const char *key,uint8_t *value)
{
    assert(h);
    if (!strcmp(key,"light")) *value=light;
    else if (!strcmp(key,"usb_hold")) *value=usb;
    else if (!strcmp(key,"brightness")) *value=2;
    else if (!strcmp(key,"timeout")) *value=255;
    else return ESP_ERR_NVS_NOT_FOUND;
    return ESP_OK;
}
static int nvs_set_u8(int h,const char *key,uint8_t value)
{
    assert(h);
    writes++;
    if (!strcmp(key,"usb_hold")) usb=value;
    else { assert(!strcmp(key,"light")); light=value; }
    return ESP_OK;
}
static int nvs_commit(int h) { assert(h); commits++; return failure; }
#include "../firmware/token_board/main/prefs.c"

int main(void)
{
    controls_t c;
    controls_init(&c,0);
    prefs_init(&c,false);
    assert(c.nvs_error && !c.level);
    prefs_init(&c,true);
    assert(c.nvs_error && c.level==2 && c.prefs.light && c.prefs.timeout==1);
    c.prefs.light=0;
    prefs_save(&c,false);
    c.now=1499;
    prefs_save(&c,false);
    assert(!writes);
    c.now++;
    prefs_save(&c,false);
    prefs_save(&c,true);
    assert(writes==1 && commits==1);
    controls_init(&c,0);
    prefs_init(&c,true);
    assert(!c.prefs.light);
    usb_update(&c,true,0);
    usb_update(&c,true,250);
    prefs_save(&c,true);
    assert(writes==1 && commits==1 && usb_holding(&c));
    c.prefs.hold=1; // Existing manual HOLD must survive temporary USB AUTO.
    saved=pending=c.prefs;
    handle_key(&c,UP,true);
    assert(idle_limit(&c)==60000 && c.prefs.hold);
    prefs_save(&c,true);
    usb_update(&c,false,500);
    usb_update(&c,false,750);
    prefs_save(&c,true);
    assert(!idle_limit(&c) && c.prefs.hold && writes==1 && commits==1);
    c.view=SETTINGS;
    c.row=6;
    handle_key(&c,OK,false);
    prefs_save(&c,true);
    assert(writes==2 && commits==2 && !usb);
    controls_init(&c,0);
    prefs_init(&c,true);
    assert(!c.prefs.usb_hold);
    failure=1;
    c.prefs.light=1;
    prefs_save(&c,true);
    prefs_save(&c,true);
    assert(writes==3 && commits==3 && !strcmp(c.toast,"NVS ERR"));
    puts("NVS restore, invalid value, dirty debounce, failure isolation passed");
}
