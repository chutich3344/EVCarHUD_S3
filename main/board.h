/* Phan cung ESP32-2432S028 ("Cheap Yellow Display" 2.8"): man hinh SPI 320x240 (ILI9341 hoac ST7789),
 * cam ung XPT2046, den nen, LED RGB, loa, quang tro. Chan GPIO trong menuconfig > EVCarHUD. */
#pragma once
#include <stdbool.h>
#include "lvgl.h"

lv_display_t *board_display_init(void);      /* LVGL + man hinh ngang 320x240 + cam ung; den nen van tat */
bool board_ui_lock(void);                    /* moi thao tac LVGL ngoai task LVGL phai nam trong lock/unlock */
void board_ui_unlock(void);
uint32_t board_lvgl_beat(void);              /* 30/11: tang moi vong task LVGL */
const char *board_ui_holder(void);           /* task dang giu khoa UI ("-" = khong ai) */
void board_set_rotated(bool on);             /* xoay hinh + cam ung 180 do (khong luu: main.c luu NVS) */
bool board_get_rotated(void);
const char *board_lcd_name(void);            /* chip man hinh dang dung: "ILI9341" / "ST7789" */
void board_set_backlight(int percent);       /* 0..100 */
void board_set_led(bool r, bool g, bool b);  /* LED RGB tren board */
void board_set_volume(int percent);         /* am luong loa 0..100 (0 = tat tieng) */
void board_beep(int times);                  /* tit ngan qua loa (khong chan: xep cho task rieng) */
int board_light_raw(void);                   /* quang tro 0..4095; -1 neu tat trong menuconfig */
