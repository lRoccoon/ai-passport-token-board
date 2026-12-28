#include "board.h"
#include <limits.h>
#include <stdio.h>
#include <assert.h>
uint16_t pixels[HEIGHT][WIDTH];
static int phase, duty, draws;
#define LEDC_LOW_SPEED_MODE 1
#define LEDC_CHANNEL_0 0
#define ESP_ERROR_CHECK(expr) assert((expr)==0)
static int power;
#define esp_lcd_panel_draw_bitmap(...) (assert(power==0 && phase==0),draws++,0)
#define esp_lcd_panel_io_tx_param(io,cmd,...) command(cmd)
#define esp_lcd_panel_disp_on_off(panel,on) display(on)
#define pdMS_TO_TICKS(ms) (ms)
static int display(bool on) {
    if (on) { assert(power==4); power=0; }
    else { assert(!power && phase==2 && !duty); power=1; }
    return 0;
}
static int command(int cmd) {
    if (cmd==0x10) { assert(power==1); power=2; }
    else if (cmd==0x11) { assert(power==2 && !phase); power=3; }
    else assert(cmd==0 && !power);
    return 0;
}
static void vTaskDelay(int ticks) {
    assert(power==3 && ticks==120);
    power=4;
}
static int ledc_set_duty(int mode,int channel,int v) {
    assert(draws==(v?16:0));
    assert(!phase && mode==1 && channel==0);
    phase=1; duty=v; return 0;
}
static int ledc_update_duty(int mode,int channel) {
    assert(phase==1 && mode==1 && channel==0);
    phase=2; return 0;
}
#include "screen_show.inc"
int main(void){
    const int test[]={0,1,2,3,INT_MIN,-1,4,INT_MAX};
    const int expected[]={870,460,153,0,870,870,0,0};
    for (int i=0;i<8;i++){
        draws=phase=0;
        screen_show(test[i]);
        assert(phase==2 && duty==expected[i] && draws==(duty?16:0));
        assert(power==(duty?0:2));
        printf("level=%d duty=%d stripes=%d set-before-update OK\n",test[i],duty,draws);
    }
    puts("PWM zero -> DISP_OFF -> SLPIN, SLPOUT -> 120 ms -> DISP_ON -> frame -> PWM passed");
}
