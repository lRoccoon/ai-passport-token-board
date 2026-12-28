#pragma once
#include "dash_proto.h"

enum key { NONE, UP, DOWN, OK };
enum action { IDLE, DRAW, SYNC, FORCE, SLEEP };
enum view { BROWSE, SETTINGS, CONFIRM };
enum { BOTH, WEEK, HOURS };
enum { AGE, CLOCK, OFF };
enum { MENU_ROWS=9, VISIBLE_ROWS=6 };
typedef struct {
    uint8_t left, window, sync_time, light, timeout, hold, brightness, usb_hold;
} prefs_t;
typedef struct {
    enum key candidate, held;
    uint32_t changed, since;
    bool consumed, blocked;
} gesture_t;
typedef struct {
    prefs_t prefs;
    gesture_t key;
    enum view view;
    int page, level, row, scroll;
    uint32_t last_key, armed, now, toast_at, requested;
    uint32_t usb_changed;
    bool usb_candidate, usb_host, usb_override;
    bool syncing, src_error, nvs_error;
    const char *source;
    char toast[24];
} controls_t;

void controls_init(controls_t *c,uint32_t now);
void brightness(controls_t *c,int level,uint32_t now);
enum action keys(controls_t *c,int mv,uint32_t now);
enum action handle_key(controls_t *c,enum key k,bool long_press);
enum action usb_update(controls_t *c,bool host,uint32_t now);
bool usb_holding(const controls_t *c);
uint32_t idle_limit(const controls_t *c);
int countdown(const controls_t *c);
void toast(controls_t *c,const char *msg);
void prefs_init(controls_t *c,bool ready);
void prefs_save(controls_t *c,bool flush);
