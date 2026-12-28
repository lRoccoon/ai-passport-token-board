#pragma once
#include "ui.h"
enum { BACKLIGHT=21, WIDTH=240, HEIGHT=320 };
extern uint16_t pixels[HEIGHT][WIDTH];
extern const uint8_t font[95][5];
void render(const dash_state_t *s, const controls_t *c, unsigned age);
void board_init(void);
int button_mv(void);
void battery(dash_state_t *s);
bool screen_start(void);
void screen_show(int level);
void sleep_board(void);

extern controls_t controls;
int64_t board_time(void);
bool usb_connected(void);
void write_usb(const char *buf,int n);
void console_start(dash_cache_t *rtc, bool enabled);
void console_action(enum action act, bool refresh);
enum transport { USB, BLE };
void feed(enum transport source,unsigned char ch);
void reset_ble_line(void);
