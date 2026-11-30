/* 30/11: ghi log ra the nho microSD (khe the tren CYD: CS IO5, SCK IO18, MOSI IO23, MISO IO19 - bus SPI3).
 * Moi lan bat HUD tao 1 file /sd/HUDLOG/Lnnnn.TXT (chu thuong, mo bang Notepad). Khong co the thi bo qua, HUD chay binh thuong.
 * Ghi khong chan: dong log vao vong dem RAM, task rieng ghi xuong the moi 2 s (rut dien chi mat toi da ~2 s cuoi). */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool sdlog_start(void);                          /* gan the + mo file + bat ghi ESP_LOG; false = khong co the */
void sdlog_line(const char *fmt, ...);           /* them 1 dong (tu them gio + xuong dong). Goi duoc tu moi task */
int sdlog_state(void);                           /* 0 chua gan, 1 dang ghi, -1 khong co the / loi */
const char *sdlog_file(void);                    /* ten file dang ghi ("" neu khong) */
unsigned sdlog_lost(void);                       /* so byte bo do vong dem day */

#ifdef __cplusplus
}
#endif
