/* 30/11: ghi lai loi lam HUD sap (panic / abort / tran ngan xep / watchdog) vao RTC (con sau khi khoi dong lai),
 * dem so lan sap lien tiep de vao "che do an toan" (tat bot phan moi) va bao len man / log / the nho. */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void crash_boot(void);                 /* goi som nhat trong app_main */
int crash_bad_boots(void);             /* so lan sap lien tiep (0 = binh thuong) */
void crash_stage(int s);               /* danh dau dang khoi dong toi buoc nao (ghi vao ban ghi loi) */
void crash_ok(void);                   /* chay on dinh (>= 90 s): xoa dem sap */
bool crash_text(char *b, size_t n);
void crash_watch_start(void);
void crash_note(const char *why);      /* sap tu khoi dong lai co chu y: ghi ly do de hien o lan bat sau */          /* canh treo: LVGL dung 15 s / khoi dong qua 40 s -> ghi lai + khoi dong lai */    /* mo ta loi lan truoc, false = lan truoc khong sap */

#ifdef __cplusplus
}
#endif
