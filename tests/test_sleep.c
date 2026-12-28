// Exercise the production shutdown path with GPIO/ADC and stack calls recorded.
#include "board.h"
#include <assert.h>
#include <stdio.h>

enum { GPIO_NUM_0=0, ESP_GPIO_WAKEUP_GPIO_LOW=4, ESP_OK=0, GPIO_MODE_OUTPUT=2,
       LEDC_LOW_SPEED_MODE=1, LEDC_CHANNEL_0=0 };
static int step, samples, stuck;
static bool panel=true,backlight_ready=true;
#define ESP_ERROR_CHECK(expr) assert((expr)==ESP_OK)
#define pdMS_TO_TICKS(ms) (ms)
static int esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(uint64_t mask,int mode)
{
    assert(step++==0 && mask==1 && mode==ESP_GPIO_WAKEUP_GPIO_LOW);
    return ESP_OK;
}
static void board_ble_stop(void) { assert(step++==1); }
void screen_show(int level) { assert(step++==2 && level==3); }
static void ledc_stop(int mode,int channel,int value)
{
    assert(step++==3 && mode==1 && channel==0 && value==0);
}
static void gpio_reset_pin(int pin) { assert(step++==4 && pin==21); }
static void gpio_set_direction(int pin,int mode) { assert(step++==5 && pin==21 && mode==2); }
static void gpio_set_level(int pin,int value) { assert(step++==6 && pin==21 && value==0); }
static int gpio_hold_en(int pin) { assert(step++==7 && pin==21); return ESP_OK; }
static void gpio_deep_sleep_hold_en(void) { assert(step++==8); }
static void vTaskDelay(int ms) { assert(step==1 && ms==20); }
int button_mv(void) { samples++; return stuck?-1:samples==4?500:2100; }
static void esp_deep_sleep_start(void) { assert(step++==9 && samples==9); }
#include "sleep_board.inc"

int main(void)
{
    stuck=1;
    sleep_board();
    assert(step==1 && samples==150);
    stuck=step=samples=0;
    sleep_board();
    assert(step==10);
    puts("Deep sleep: GPIO0 low wake, BLE stop, panel off, GPIO21 held low, 5 released samples passed");
}
