#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { DASH_MAX = 1024, RELEASE_MV = 1900 };
typedef struct {
    bool present;
    enum role { LONG, SHORT, EXTRA } role;
    char label[7];
    uint32_t span_s;
    int pct_x10, ideal_x10, pace_delta_x10;
    uint32_t reset;
    char date[16], left[8];
} window_t;
typedef struct {
    bool present;
    int32_t used, total, left, top_used, top_total, top_left;
    int32_t days, daily, mtok;
} money_t;
typedef struct {
    bool ok;
    int icon;
    char title[11], sub[21];
    window_t w[4];
    money_t money;
    char route[11];
    int32_t cents;
} route_t;
typedef struct {
    uint32_t ts;
    int tz;
    route_t r[4];
    int mv, percent;
    char clock[6];
} dash_state_t;
typedef struct {
    uint32_t magic;
    dash_state_t data;
    uint32_t crc;
} dash_cache_t;

bool dash_parse_line(const char *line, dash_state_t *out);
void dash_tick(dash_state_t *s, uint32_t age);
void dash_save(dash_cache_t *cache, const dash_state_t *s);
bool dash_restore(const dash_cache_t *cache, dash_state_t *out);
