#pragma once
#include <stdbool.h>

void board_ble_start(void);
void board_ble_poll(void);
void board_ble_stop(void);
bool board_ble_connected(void);
void write_ble(const char *buf,int n);
