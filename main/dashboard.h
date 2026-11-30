/* EVCarHUD S3 - giao dien LVGL 9 cho man hinh 2.8" ngang 320x240.
 * Giao dien chi nhan du lieu qua cac ham ui_set_*, khong goi truc tiep phan cung hay giao thuc
 * (dashboard_hlp.c giai ma Waze Mod HLP/1 roi goi vao day). Moi ham phai goi trong khoa LVGL (board_ui_lock). */
#ifndef DASHBOARD_H
#define DASHBOARD_H

#if defined(__has_include)
#  if __has_include("lvgl.h")
#    include "lvgl.h"
#  else
#    include "lvgl/lvgl.h"
#  endif
#else
#  include "lvgl.h"
#endif
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UI_W 320
#define UI_H 240

/* Canh bao sap toi (ma theo HLP `alr`, 0..75). dist/value = -1 neu khong co. */
typedef struct {
    int code;
    int dist;      /* met */
    int value;     /* km/h, chi co voi SPEED_DROP (8) */
} ui_alert_t;

enum { UI_CHIP_NONE = 0, UI_CHIP_CAMERA = 1, UI_CHIP_NOPASS = 2 };
enum { UI_GPS_GOOD = 0, UI_GPS_WEAK, UI_GPS_LOST };
enum { UI_MODE_AUTO = 0, UI_MODE_DAY = 1, UI_MODE_NIGHT = 2 };
enum { UI_LEVEL_OK = 0, UI_LEVEL_NEAR = 1, UI_LEVEL_OVER = 2 };   /* toc do so voi gioi han */

void dashboard_create(lv_obj_t *screen);
lv_obj_t *ui_screen(void);                               /* man bang dieu khien (dashboard_create) */
enum { UI_SRC_WAZE = 0, UI_SRC_GOFA = 1, UI_SRC_VML = 2 };   /* VML = VietMap Live (Bluetooth SPP, gia HUD H1V) */              /* nguon du lieu dan duong (chon trong cai dat > Ket noi) */
lv_obj_t *ui_splash_create(const char *version, int source);   /* man chao: logo + "Ket noi voi" Waze/GOFA (chua nap) */
lv_obj_t *ui_partner_tile(lv_obj_t *parent, int source, int size);   /* o logo Waze / GOFA */

/* --- toc do / dong ho --- */
void ui_set_speed(int kmh);
void ui_set_speed_limit(int kmh);                 /* 0 = chua biet: an bien, khong canh bao */
void ui_set_time(int hour, int minute, int wday); /* wday: 0 = Chu nhat ... 6 = Thu bay, -1 = chua biet */
int ui_get_speed(void);
void ui_set_date(int day, int month);
void ui_set_clock_synced(bool synced);            /* false: gio uoc tinh (chua chinh theo dien thoai) */             /* ngay 1..31, thang 1..12 (man cho) */
bool ui_get_clock(int *h, int *m);                /* false: chua co gio tu dien thoai */

/* --- du lieu dan duong (Waze HLP) --- */
void ui_set_nav(bool active, int turn, int dist_m, int exit_n, const char *street, int turn2);
void ui_set_route(const char *eta, int remaining_m, int remaining_min);   /* eta rong va remaining <= 0: hien dong ho */
void ui_set_alerts(const ui_alert_t *alerts, int n);   /* gan -> xa; n = 0: khong co canh bao */
void ui_set_chip(int kind, const char *text);
void ui_set_signal(bool ok);                           /* false: chua co du lieu tu dien thoai -> man cho */
void ui_set_phone(bool connected);                     /* dien thoai noi Bluetooth (man cho: "Da ket noi dien thoai") */
void ui_set_waze(bool on);                             /* false: chi co toc do GPS, chua co du lieu Waze */
void ui_set_gps(int level);
void ui_set_hint(const char *text);
/* --- VietMap Live (ban 2.8 VML): app gui anh thay vi ma huong re / so bien ---
 * Anh do vml_link.c giai tu JPEG 60x60. NULL = dung hinh mac dinh. Doi noi dung anh: truyen con tro khac (2 bo dem luan phien). */
void ui_set_nav_icon(const lv_image_dsc_t *img);       /* mui ten re (A8, to theo mau chu) thay arrow_for_turn */
void ui_set_vml_debug(const char *t);               /* VML thu: chuoi do o dong tren (rong = an) */
void ui_src_click(void);                             /* 30/11 ban gop: cham o nguon = doi app giu HUD (weak) */
void ui_set_gps_mod(int state, int sats);                    /* 30/11: o GPS thanh tren: 0 khong co module, 1 chua fix, 2 da fix */
void ui_set_links(unsigned mask, int owner, bool manual);   /* 30/11: app dang noi (bit UI_SRC_*), app giu HUD, chon tay */
void ui_set_speed_gps(int kmh);                      /* 30/11: toc do module GPS (uu tien: 3 s sau do bo qua ui_set_speed) */
void ui_src_long_press(void);                       /* v14: giu ~2,5 s o nguon (VML) goc tren phai (weak, ban VML: khoi dong lai HUD/Bluetooth) */
void ui_info_long_press(void);                      /* goi khi giu lau tren bang ui_info (weak, ban VML: xoa log) */
void ui_set_alert_text(const char *t);               /* VML: chu kem canh bao, hien o the canh bao khi khong dan duong */
void ui_set_alert_icon(const lv_image_dsc_t *img);     /* anh o canh bao duoi (bien tiep theo / camera...) */
void ui_set_limit_icon(const lv_image_dsc_t *img);     /* anh bien gioi han hien tai thay vong so (khi khong biet so) */
void ui_set_keep_on(bool on);                          /* co du lieu dan duong (khong co toc do): giu man chay, khong ve man cho */                    /* bo qua: man cho tu hien "Cho ket noi Waze..." */

/* --- Ngay / Dem ---
 * Tu dong: theo cam bien anh sang neu board co (ui_set_ambient), khong thi theo gio (6:00-18:00 la ngay).
 * Cham man hinh hoac bam BOOT: Tu dong -> Ngay -> Dem. */
void ui_set_mode(int mode);
int ui_get_mode(void);
/* xADAS (xadas.c bao): kind -1 tat, 0 an toan, 1 gan, 2 qua gan, 3 khong co so; num/unit so met; minlab "TOI THIEU 55 m";
 * chip: chu chip khi khong co so; color UI_XA_* (0 xam .. 5); dim: nhip chop khi qua gan */
void ui_xadas_state(int kind, const char *num, const char *unit, const char *minlab, const char *chip, int color, bool dim);
bool ui_is_night(void);                                /* giao dien dang o che do Dem */
/* 23/11: den giao thong tu app LANE (goi T1 qua dich vu 4556d001): col 'R' / 'Y' / 'G', 0 = het; sec < 0 = khong co so.
 * Ve o o duoi the bien (xADAS gan / qua gan van uu tien), tu bo sau 3 s khong co goi. */
void ui_tlight(char col, int sec);
void ui_cycle_mode(void);
void ui_set_ambient(int dark);                         /* 1 toi, 0 sang, -1 khong co cam bien */
void ui_set_mode_hook(void (*cb)(int mode));           /* nguoi dung doi che do: de luu NVS */
void ui_set_night_hook(void (*cb)(bool night));        /* giao dien vua doi sang Ngay/Dem: board chinh den nen */
void ui_rotate(void);                                  /* xoay 180 do (bam BOOT 2 lan khi khong mo cai dat; giu BOOT 1-3 s roi tha = mo cai dat) */
void ui_set_rotate_hook(void (*cb)(void));             /* bam BOOT 2 lan: board xoay 180 do */
void ui_set_level_hook(void (*cb)(int level));         /* UI_LEVEL_*: board bat den LED / loa */
void ui_toast(const char *text);
void ui_info(const char *text, int ms);
bool ui_info_set(const char *text);                     /* doi chu bang ui_info dang hien, false = da tat */
void ui_speed_long_press(void);                         /* v15: giu 3 s o toc do (weak, ban VML: man kiem tra GPS) */                  /* bang chu toan man (ban thu: tom tat log), cham de tat */
/* --- loa ---
 * Tieng tit theo trang thai: 1 tieng khi co canh bao moi (camera, canh sat...) va khi con 100 m toi cho re;
 * 2 tieng khi vuot toc do (nhac lai moi 8 giay neu van vuot). Giu tay 5 giay tren man hinh: man cai dat am luong. */
bool ui_settings_shown(void);                          /* man cai dat dang mo */
void ui_open_settings(void);                           /* mo man cai dat am luong (giu tay 5 giay) */
void ui_open_settings_page(int page);                  /* 0 = Am thanh, 1 = Ket noi */
void ui_set_source(int source);                        /* nguon da luu (NVS), UI_SRC_* */
void ui_set_source_hook(void (*cb)(int source));       /* nguoi dung doi nguon: luu NVS (chay nguon moi sau khi bam RST) */
enum { UI_KEY_NEXT = 0, UI_KEY_OK = 1 };
bool ui_settings_key(int key);                         /* nut BOOT khi cai dat dang mo: 1 lan = muc ke, 2 lan = chon. false = cai dat dang dong */
void ui_gofa_debug(const char *state, const char *last);   /* che do GOFA: dai duoi man hinh hien goi Bluetooth vua nhan */
void ui_set_mac(const char *mac);                      /* MAC Bluetooth "AA:BB:.." hien o trang Ket noi (dang ky GOFA) */
void ui_test_switch(int source);                       /* chi de chup anh xem truoc: man "Da chon" + MAC */
void ui_set_sound(bool on, int volume);                /* gia tri da luu (NVS), volume 10..100 */
void ui_set_beep_hook(void (*cb)(int times));          /* giao dien muon phat n tieng tit */
void ui_set_sound_hook(void (*cb)(bool on, int volume)); /* nguoi dung doi am luong: board dat loa + luu NVS */                       /* thong bao nho 2 giay o giua man hinh */

#ifdef __cplusplus
}
#endif
#endif
