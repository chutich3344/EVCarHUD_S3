/* Gia lap ban 2.8 gop (30/11): VietMap Live + Waze Mod + GOFA cung noi HUD, chuyen app theo src_arb.c THAT.
 * Moi app ve "trang thai mau" cua minh khi duoc giu HUD (hook gain), giong vml_repaint / Waze `dev` / GOFA phat lai goi.
 * Build: xem lenh o cuoi file. Ra: <out>/gop_*.bmp + <out>/frames/fNNNN.bmp + <out>/frames/cap.txt (chu tung khung). */
#include "lvgl.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "dashboard.h"
#include "src_arb.h"
#include <math.h>

/* bien "60" mau thay anh VML gui (giong preview_vml.c) */
static uint16_t sign_px[60 * 60 * 3 / 2];
static lv_image_dsc_t sign_d;
static void mk_sign(void)
{
    for (int y = 0; y < 60; y++)
        for (int x = 0; x < 60; x++) {
            int dx = x - 30, dy = y - 30, r2 = dx * dx + dy * dy;
            sign_px[y * 60 + x] = r2 <= 29 * 29 ? (r2 >= 23 * 23 ? 0xF800 : 0xFFFF) : 0x0000;
        }
    for (int y = 21; y <= 39; y++)
        for (int x = 17; x <= 43; x++) {
            int lx = x < 30 ? x - 17 : x - 31;
            if (lx < 0 || lx > 11) continue;
            bool edge = lx <= 2 || lx >= 9 || y <= 23 || y >= 37 || (x < 30 && y >= 29 && y <= 31);
            if (x < 30 && lx >= 9 && y < 29) edge = false;
            if (edge) sign_px[y * 60 + x] = 0x0000;
        }
    uint8_t *al = (uint8_t *)(sign_px + 3600);
    for (int y = 0; y < 60; y++)
        for (int x = 0; x < 60; x++) {
            float dx = x + 0.5f - 30, dy = y + 0.5f - 30, dd = 30 - sqrtf(dx * dx + dy * dy);
            al[y * 60 + x] = dd >= 1 ? 255 : dd <= 0 ? 0 : (uint8_t)(dd * 255);
        }
    sign_d.header.magic = LV_IMAGE_HEADER_MAGIC; sign_d.header.cf = LV_COLOR_FORMAT_RGB565A8;
    sign_d.header.w = 60; sign_d.header.h = 60; sign_d.header.stride = 120;
    sign_d.data_size = 3600 * 3; sign_d.data = (const uint8_t *)sign_px;
}

void board_beep(int times) { (void)times; }
void ui_src_click(void) { arb_next(); }               /* nhu vml_link.c */
static uint16_t fb[UI_W * UI_H];
static uint32_t now;
static uint32_t tick_cb(void) { return now; }
int64_t esp_timer_get_time(void) { return (int64_t)now * 1000; }

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    const uint16_t *s = (const uint16_t *)px;
    for (int y = a->y1; y <= a->y2; y++)
        for (int x = a->x1; x <= a->x2; x++) fb[y * UI_W + x] = *s++;
    lv_display_flush_ready(d);
}
static void run(int ms) { for (int t = 0; t < ms; t += 10) { now += 10; lv_timer_handler(); } }
static void save_bmp(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int row = UI_W * 3, size = 54 + row * UI_H, w = UI_W, hh = -UI_H;
    uint8_t h[54] = {'B', 'M'};
    memcpy(h + 2, &size, 4); h[10] = 54; h[14] = 40;
    memcpy(h + 18, &w, 4); memcpy(h + 22, &hh, 4); h[26] = 1; h[28] = 24;
    fwrite(h, 1, 54, f);
    for (int i = 0; i < UI_W * UI_H; i++) {
        uint16_t c = fb[i];
        uint8_t bgr[3] = {(uint8_t)((c & 0x1F) << 3), (uint8_t)(((c >> 5) & 0x3F) << 2), (uint8_t)((c >> 11) << 3)};
        fwrite(bgr, 1, 3, f);
    }
    fclose(f);
}
static const char *outdir;
static int frame_no;
static char cap[160];
static FILE *capf;
static void shot(const char *name)
{
    char p[300];
    if (name) { snprintf(p, sizeof p, "%s/gop_%s.bmp", outdir, name); save_bmp(p); }
    snprintf(p, sizeof p, "%s/frames/f%04d.bmp", outdir, frame_no++);
    save_bmp(p);
    fprintf(capf, "%s\n", cap);
}
static void say(const char *c) { snprintf(cap, sizeof cap, "%s", c); }

/* ---- 3 app gia: dang gui du lieu hay khong ---- */
static bool sending[3];
static void tick_apps(void)                          /* moi 250 ms: app dang gui -> arb_data */
{
    for (int i = 0; i < 3; i++)
        if (sending[i] && arb_up(i)) arb_data(i);
}
static void hold(int n) { for (int i = 0; i < n; i++) { run(250); tick_apps(); shot(NULL); } }

static void paint_vml(void)
{
    ui_set_phone(true); ui_set_signal(true); ui_set_waze(true);
    ui_set_speed_limit(50);
    ui_set_nav(false, 0, -1, 0, "Nguyễn Văn Linh", 0);
    ui_alert_t a = {8, 360, -1};
    ui_set_alert_icon(&sign_d);
    ui_set_alerts(&a, 1);
}
static void paint_waze(void)
{
    ui_set_phone(true); ui_set_signal(true); ui_set_waze(true);
    ui_set_speed_limit(60);
    ui_set_nav(true, 3, 280, 0, "Võ Văn Kiệt", 0);
    ui_set_alerts(NULL, 0);
}
static void paint_gofa(void)
{
    ui_set_phone(true); ui_set_signal(true); ui_set_waze(true);
    ui_set_speed_limit(80);
    ui_set_nav(true, 2, 650, 0, "C.T TP.HCM - Long Thành", 0);
    ui_set_alerts(NULL, 0);
}

int main(int argc, char **argv)
{
    outdir = argc > 1 ? argv[1] : ".";
    mk_sign();
    char cp[300];
    snprintf(cp, sizeof cp, "%s/frames/cap.txt", outdir);
    capf = fopen(cp, "w");
    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *d = lv_display_create(UI_W, UI_H);
    static uint16_t buf[UI_W * UI_H];
    lv_display_set_buffers(d, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush_cb);
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_screen_load(scr);
    dashboard_create(scr);
    ui_set_mode(UI_MODE_NIGHT);
    ui_set_time(19, 20, 1);
    ui_set_clock_synced(true);
    arb_hooks(UI_SRC_VML, paint_vml, NULL);
    arb_hooks(UI_SRC_WAZE, paint_waze, NULL);
    arb_hooks(UI_SRC_GOFA, paint_gofa, NULL);
    ui_set_speed_gps(42);
    run(400);

    say("1. Chỉ VietMap Live nối (Bluetooth thường): VML giữ HUD");
    arb_conn(UI_SRC_VML, true); sending[UI_SRC_VML] = true; run(300); shot("1_chi_vml"); hold(12);

    say("2. Waze Mod nối thêm (BLE): ô 'waze' viền mờ, VML vẫn giữ vì đang gửi");
    arb_conn(UI_SRC_WAZE, true); sending[UI_SRC_WAZE] = true; run(300); shot("2_them_waze"); hold(12);

    say("3. VML im 10 giây (không gửi biển/rẽ), Waze đang gửi: tự chuyển sang Waze");
    sending[UI_SRC_VML] = false;
    for (int i = 0; i < 48; i++) { run(250); tick_apps(); if (i % 4 == 0) shot(NULL); }
    run(300); shot("3_vml_im_chuyen_waze"); hold(10);

    say("4. Chạm ô nguồn: chuyển tay về VML (viền trắng = đang chọn tay, không tự chuyển)");
    ui_src_click(); sending[UI_SRC_VML] = true; run(400); shot("4_cham_ve_vml"); hold(14);

    say("5. App GOFA nối thêm: 2 ô viền mờ (waze, GOFA)");
    arb_conn(UI_SRC_GOFA, true); sending[UI_SRC_GOFA] = true; run(300); shot("5_them_gofa"); hold(12);

    say("6. Chạm ô nguồn lần nữa: VML -> Waze -> GOFA (vòng lần lượt)");
    ui_src_click(); run(300); hold(6);
    ui_src_click(); run(400); shot("6_cham_sang_gofa"); hold(10);

    say("7. GOFA ngắt: tự về app đang gửi gần nhất");
    arb_conn(UI_SRC_GOFA, false); sending[UI_SRC_GOFA] = false; run(400); shot("7_gofa_ngat"); hold(12);

    say("8. Tốc độ: module GPS luôn ưu tiên, app nào giữ HUD cũng vậy");
    for (int v = 42; v <= 58; v += 2) { ui_set_speed_gps(v); run(250); tick_apps(); shot(NULL); }
    shot("8_gps_uu_tien"); hold(8);
    fclose(capf);
    return 0;
}
/* cc -O1 -DCONFIG_EVCARHUD_VML=1 -DXADAS_NO_BLE -DLV_CONF_INCLUDE_SIMPLE -I. -Istub -Ilvgl -I$M $M/dashboard.c $M/dashboard_hlp.c \
 *    $M/hlp.c $M/gofa.c $M/xadas.c $M/demo.c $M/dashboard_signs.c $M/ui_font_*.c $M/ui_logo.c $M/src_arb.c preview_gop.c build/*.o -lm */
