/* Ban 2.8 gop (30/11): 3 app cung noi HUD (VietMap Live qua SPP, Waze Mod / GOFA qua BLE) -> chon 1 app "giu HUD".
 * Luat (giong P4 1.0.48 da chay that voi GOFA / Waze, them VML):
 *   1. App nao noi va gui du lieu truoc thi giu HUD (o nguon goc tren phai hien ten app do).
 *   2. App dang giu im qua lau (Waze 4 s, GOFA 8 s, VML 10 s: chi tinh goi du lieu, khong tinh nhip tim 02FF)
 *      ma app khac dang gui -> chuyen sang app kia.
 *   3. App dang giu ngat -> chuyen sang app con noi (app gui gan nhat).
 *   4. Cham o nguon: doi tay sang app ke tiep dang noi; da chon tay thi giu (khong tu chuyen theo luat 2) toi khi app
 *      do ngat hoac cham lai. Giu o nguon 2,5 s = khoi dong lai Bluetooth (nhu v14).
 *   Toc do: module GPS luon uu tien (dashboard ui_set_speed_gps); bien / re / canh bao chi lay tu app dang giu.
 * Moi ham goi khi DANG GIU khoa UI (board_ui_lock). */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* nguon: dung so UI_SRC_* (0 Waze, 1 GOFA, 2 VML) */
#define ARB_N 3

void arb_conn(int src, bool up);        /* app vua noi / ngat */
bool arb_data(int src);                 /* app vua gui du lieu: true = app nay dang giu HUD (ve len man) */
int arb_owner(void);                    /* -1 = chua app nao */
bool arb_up(int src);
void arb_next(void);                    /* cham o nguon: chuyen tay sang app ke tiep dang noi */
/* Moi nguon dang ky ham duoc goi khi nhan HUD (ve lai trang thai cua minh) / mat HUD. Goi trong khoa UI. */
void arb_hooks(int src, void (*gain)(void), void (*lose)(void));

#ifdef __cplusplus
}
#endif
