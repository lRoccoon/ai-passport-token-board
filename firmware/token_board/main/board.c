#include "board.h"
#include "ble.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali_scheme.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_sleep.h"


static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t cal;
static i2c_master_bus_handle_t bus;

void board_init(void)
{
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0, .sda_io_num = 10, .scl_io_num = 7,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true, // I2C only
    };
    if (i2c_new_master_bus(&cfg, &bus) != ESP_OK) puts("I2C unavailable");
    const adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    const adc_oneshot_chan_cfg_t channel = {
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT
    };
    const adc_cali_curve_fitting_config_t curve = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_0,
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT
    };
    if (gpio_set_pull_mode(GPIO_NUM_0, GPIO_FLOATING) ||
        adc_oneshot_new_unit(&unit, &adc) ||
        adc_oneshot_config_channel(adc, ADC_CHANNEL_0, &channel) ||
        adc_cali_create_scheme_curve_fitting(&curve, &cal)) {
        cal = NULL;
        puts("ADC unavailable: keys and sleep disabled");
    }
}

int button_mv(void)
{
    int sum = 0, raw, mv;
    if (!cal) return -1;
    for (int i = 0; i < 4; i++) {
        if (adc_oneshot_read(adc, ADC_CHANNEL_0, &raw)) return -1;
        sum += raw;
    }
    return adc_cali_raw_to_voltage(cal, sum / 4, &mv) ? -1 : mv;
}


static bool read_regs(int addr, uint8_t reg, uint8_t *data, size_t n)
{
    i2c_master_dev_handle_t dev;
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr,
        .scl_speed_hz = 100000,
    };
    if (!bus || i2c_master_bus_add_device(bus, &cfg, &dev)) return false;
    esp_err_t err = i2c_master_transmit_receive(dev, &reg, 1, data, n, 25);
    i2c_master_bus_rm_device(dev);
    return err == ESP_OK;
}

void battery(dash_state_t *p)
{
    uint8_t data[3], mode; // VCELL high, low, SOC integer
    bool ok = read_regs(0x63, 0x08, &mode, 1) && mode == 0 &&
              read_regs(0x63, 0x02, data, sizeof data);
    int raw = ok ? ((data[0] << 8 | data[1]) & 0x3fff) : 0;
    int mv = raw * 5 / 16; // 312.5 uV/LSB
    bool valid = ok && mv >= 2500 && mv <= 4500 && data[2] <= 100;
    p->mv = valid ? mv : -1;
    p->percent = valid ? data[2] : -1;
}
static esp_lcd_panel_handle_t panel;
static esp_lcd_panel_io_handle_t io;
#define TRY(call) do { if ((call) != ESP_OK) return false; } while (0)
static bool init_screen(void)
{
    const spi_bus_config_t pins = {
        .mosi_io_num = 9, .sclk_io_num = 8, .miso_io_num = -1,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 240 * 20 * 2,
    };
    const esp_lcd_panel_io_spi_config_t spi = {
        .cs_gpio_num = 1, .dc_gpio_num = 20, .spi_mode = 0, .pclk_hz = 80000000,
        .trans_queue_depth = 4, .lcd_cmd_bits = 8, .lcd_param_bits = 8,
    };
    const esp_lcd_panel_dev_config_t lcd = {
        .reset_gpio_num = -1, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB, .bits_per_pixel = 16,
    };
    TRY(spi_bus_initialize(SPI2_HOST, &pins, SPI_DMA_CH_AUTO));
    TRY(esp_lcd_new_panel_io_spi(SPI2_HOST, &spi, &io));
    TRY(esp_lcd_new_panel_st7789(io, &lcd, &panel));
    TRY(esp_lcd_panel_reset(panel));
    TRY(esp_lcd_panel_init(panel));
    // ST7789P3 register values from FoloToy components/bsp/src/bsp_display.c
    static const struct { uint8_t cmd, n, data[14]; } regs[] = {
        {0xb2,5,{5,5,0,0x33,0x33}}, {0xb7,1,{0x35}}, {0xbb,1,{0x21}},
        {0xc0,1,{0x2c}}, {0xc2,1,{1}}, {0xc3,1,{11}}, {0xc4,1,{0x20}},
        {0xc6,1,{15}}, {0xd0,2,{0xa7,0xa1}}, {0xd0,2,{0xa4,0xa1}}, {0xd6,1,{0xa1}},
        {0xe0,14,{0xd0,4,8,10,9,5,0x2d,0x43,0x49,9,0x16,0x15,0x26,0x2b}},
        {0xe1,14,{0xd0,3,9,10,10,6,0x2e,0x44,0x40,0x3a,0x15,0x15,0x26,0x2a}},
    };
    for (size_t i = 0; i < sizeof regs / sizeof regs[0]; i++)
        TRY(esp_lcd_panel_io_tx_param(io, regs[i].cmd, regs[i].data, regs[i].n));
    vTaskDelay(pdMS_TO_TICKS(10));
    TRY(esp_lcd_panel_invert_color(panel, true));
    TRY(esp_lcd_panel_disp_on_off(panel, true));
    return true;
}
static bool light_on(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t ch = {
        .gpio_num = BACKLIGHT, .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0, .duty = 0,
    };
    TRY(ledc_timer_config(&timer));
    TRY(ledc_channel_config(&ch));
    return true;
}

static bool released_stably(void)
{
    int released=0;
    for (int i=0;i<150;i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
        int mv=button_mv();
        released=mv>=RELEASE_MV && mv<=3600 ? released+1 : 0;
        if (released==5) return true;
    }
    return false;
}

static bool backlight_ready;
bool screen_start(void)
{
    // Other ladder keys can also pull GPIO0 low. Reject them before lighting the LCD.
    if (esp_sleep_get_wakeup_causes() & (1u<<ESP_SLEEP_WAKEUP_GPIO)) {
        int mv=button_mv();
        if (mv>=150 && mv<RELEASE_MV &&
            esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(1ULL<<GPIO_NUM_0,
                ESP_GPIO_WAKEUP_GPIO_LOW)==ESP_OK && released_stably()) esp_deep_sleep_start();
    }
    gpio_deep_sleep_hold_dis();
    gpio_hold_dis(BACKLIGHT);
    backlight_ready=init_screen() && light_on();
    return backlight_ready;
}

void screen_show(int level)
{
    static bool asleep;
    static const int duty[]={870,460,153,0};
    if (level<0) level=0;
    if (level>3) level=3;
    if (level!=3) {
        if (asleep) {
            ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io,0x11,NULL,0));
            vTaskDelay(pdMS_TO_TICKS(120));
            ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel,true));
            asleep=false;
        }
        for (int y=0;y<HEIGHT;y+=20) {
            ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel,0,y,WIDTH,y+20,pixels[y]));
            ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io,0,NULL,0));
        }
    }
    // Only the display task changes duty. The combined API requires the fade service.
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty[level]));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
    if (level==3 && !asleep) {
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel,false));
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io,0x10,NULL,0));
        asleep=true;
    }
}

void sleep_board(void)
{
    if (esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(1ULL<<GPIO_NUM_0,
            ESP_GPIO_WAKEUP_GPIO_LOW)!=ESP_OK) return;
    if (!released_stably()) return;
    board_ble_stop();
    if (panel && backlight_ready) screen_show(3);
    ledc_stop(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0,0);
    gpio_reset_pin(BACKLIGHT);
    gpio_set_direction(BACKLIGHT,GPIO_MODE_OUTPUT);
    gpio_set_level(BACKLIGHT,0);
    ESP_ERROR_CHECK(gpio_hold_en(BACKLIGHT));
    gpio_deep_sleep_hold_en();
    esp_deep_sleep_start();
}
