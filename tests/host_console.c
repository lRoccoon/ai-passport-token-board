// Feed the production console a byte at a time with deterministic peripherals.
#include "board.h"
#include <stdio.h>
#include <string.h>
static enum transport channel;
#include <assert.h>
int64_t board_time(void) { return 5000000; }
void battery(dash_state_t *s) { s->percent=80; s->mv=3990; }
void screen_show(int level) { assert(level>=0 && level<=3); }
bool usb_connected(void) { return false; }
bool board_ble_connected(void) { return channel==BLE; }
static void emit(const char *buf,int n)
{
    assert(fwrite(buf,1,n,stdout)==(size_t)n);
    fflush(stdout);
}
void write_usb(const char *buf,int n) { if (channel==USB) emit(buf,n); }
void write_ble(const char *buf,int n) { if (channel==BLE) emit(buf,n); }
int main(int argc,char **argv)
{
    if (argc==2 && !strcmp(argv[1],"ble")) channel=BLE;
    dash_cache_t cache={0};
    controls_init(&controls,0);
    console_start(&cache,true);
    int ch;
    while ((ch=getchar())!=EOF) feed(channel,(unsigned char)ch);
    return 0;
}
