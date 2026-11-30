/* Chup anh giao dien 320x240 tren PC (khong can board): chay che do trinh dien qua bo giai ma HLP that
 * va luu vai khung hinh ra file BMP. Xem tools/pc_preview/build.sh. */
#include "lvgl.h"
#include <math.h>
#include "dashboard.h"
#include "demo.h"
#include "gofa.h"
#include <string.h>
#include "dashboard_hlp.h"
#include <stdio.h>
#include <stdlib.h>
#include "xadas.h"
void board_beep(int times) { printf("(tit %d)\n", times); }
static void xa(uint8_t st, uint8_t lv, uint8_t sp, uint16_t d, uint16_t mn)   /* 1 khung xADAS HUD Link */
{
    uint8_t b[10] = {1, 0, st, lv, 0, sp, (uint8_t)d, (uint8_t)(d >> 8), (uint8_t)mn, (uint8_t)(mn >> 8)};
    xadas_frame_t f;
    if (xadas_parse(b, sizeof b, &f)) xadas_ui_frame(&f);
}
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static uint16_t fb[UI_W * UI_H];
static uint32_t now_ms;
static uint32_t tick_cb(void) { return now_ms; }

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    const uint16_t *src = (const uint16_t *)px;
    for (int y = a->y1; y <= a->y2; y++)
        for (int x = a->x1; x <= a->x2; x++) fb[y * UI_W + x] = *src++;
    lv_display_flush_ready(d);
}

static void run(int ms)
{
    for (int t = 0; t < ms; t += 10) {
        now_ms += 10;
        lv_timer_handler();
    }
}

static void save_bmp(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int row = UI_W * 3, size = 54 + row * UI_H;
    uint8_t h[54] = {'B', 'M'};
    memcpy(h + 2, &size, 4);
    h[10] = 54; h[14] = 40;
    int w = UI_W, hh = -UI_H;                       /* chieu cao am: tu tren xuong */
    memcpy(h + 18, &w, 4); memcpy(h + 22, &hh, 4);
    h[26] = 1; h[28] = 24;
    fwrite(h, 1, 54, f);
    for (int i = 0; i < UI_W * UI_H; i++) {
        uint16_t c = fb[i];
        uint8_t bgr[3] = {(uint8_t)((c & 0x1F) << 3), (uint8_t)(((c >> 5) & 0x3F) << 2), (uint8_t)((c >> 11) << 3)};
        fwrite(bgr, 1, 3, f);
    }
    fclose(f);
    printf("da luu %s\n", path);
}


/* Gia lap nguon VietMap Live (VML) tren giao dien 2.8": du lieu dang giai duoc tu goi 40FE
 * (mui ten + met + ten duong, "Toc do tiep theo" + met). Bien tiep theo dua vao canh bao code 8 (giam toc). */
static int frame_no;
static const char *outdir;
static void shot(const char *name)
{
    char p[300];
    if (name) { snprintf(p, sizeof p, "%s/vml_%s.bmp", outdir, name); save_bmp(p); }
    snprintf(p, sizeof p, "%s/frames/f%04d.bmp", outdir, frame_no++); save_bmp(p);
}
static void hold(int n) { for (int i = 0; i < n; i++) { run(100); shot(NULL); } }


/* Anh gia lap thay JPEG cua VML: mui ten re phai (A8), bien 60 tron do so 60, camera (RGB565) */
static uint8_t arr_px[60*60];
static uint16_t sign_px[60*60*3/2], cam_px[60*60];
static lv_image_dsc_t arr_d, sign_d, cam_d;
static uint16_t carr_px[60*60*3/2]; static lv_image_dsc_t carr_d;   /* v12: mui ten mau (khong xanh) */
static void mkdsc(lv_image_dsc_t *d, void *px, lv_color_format_t cf, int bpp)
{
    memset(d, 0, sizeof *d);
    d->header.magic = LV_IMAGE_HEADER_MAGIC; d->header.cf = cf; d->header.w = 60; d->header.h = 60;
    d->header.stride = 60 * (cf == LV_COLOR_FORMAT_RGB565A8 ? 2 : bpp); d->data_size = 3600 * bpp; d->data = px;
}
static void mk_images(void)
{
    for (int y = 0; y < 60; y++) for (int x = 0; x < 60; x++) {
        int a = 0;
        if (x >= 18 && x <= 30 && y >= 26 && y <= 56) a = 255;                 /* than doc */
        if (y >= 20 && y <= 32 && x >= 18 && x <= 40) a = 255;                 /* than ngang */
        if (x >= 38 && x <= 54 && abs(y - 26) <= 54 - x) a = 255;             /* dau mui ten */
        arr_px[y*60+x] = a;
        int dx = x - 30, dy = y - 30, r2 = dx*dx + dy*dy;
        sign_px[y*60+x] = r2 <= 29*29 ? (r2 >= 23*23 ? 0xF800 : 0xFFFF) : 0x0000;
        uint16_t c = 0x0000;
        if (x >= 10 && x <= 44 && y >= 20 && y <= 42) c = 0x2104;               /* than camera */
        if (x >= 44 && x <= 54 && y >= 24 && y <= 38) c = 0x2104;
        if ((x-26)*(x-26)+(y-31)*(y-31) <= 64) c = 0x5DFF;
        if (y >= 46 && y <= 50 && x >= 10 && x <= 50) c = 0xFE60;
        cam_px[y*60+x] = c;
    }
    /* chu "60" tren bien: 2 o so vuong don gian */
    for (int y = 21; y <= 39; y++) for (int x = 17; x <= 43; x++) {
        int lx = x < 30 ? x - 17 : x - 31, inl = lx >= 0 && lx <= 11;
        if (!inl) continue;
        bool edge = lx <= 2 || lx >= 9 || y <= 23 || y >= 37 || (x < 30 && y >= 29 && y <= 31);
        if (x < 30 && lx >= 9 && y < 29) edge = false;
        if (edge) sign_px[y*60+x] = 0x0000;
    }
    mkdsc(&arr_d, arr_px, LV_COLOR_FORMAT_A8, 1);
    for (int i = 0; i < 3600; i++) { carr_px[i] = 0xFFFF; ((uint8_t *)(carr_px + 3600))[i] = arr_px[i]; }
    mkdsc(&carr_d, carr_px, LV_COLOR_FORMAT_RGB565A8, 3);
    uint8_t *al = (uint8_t *)(sign_px + 3600);
    for (int y = 0; y < 60; y++) for (int x = 0; x < 60; x++) {
        float dx = x + 0.5f - 30, dy = y + 0.5f - 30, dd = 30 - sqrtf(dx*dx + dy*dy);
        al[y*60+x] = dd >= 1 ? 255 : dd <= 0 ? 0 : (uint8_t)(dd * 255);
    }
    mkdsc(&sign_d, sign_px, LV_COLOR_FORMAT_RGB565A8, 3);
    mkdsc(&cam_d, cam_px, LV_COLOR_FORMAT_RGB565, 2);
}

int main(int argc, char **argv)
{
    mk_images();
    outdir = argc > 1 ? argv[1] : ".";
    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *d = lv_display_create(UI_W, UI_H);
    static uint16_t buf[UI_W * UI_H];
    lv_display_set_buffers(d, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush_cb);

    lv_screen_load(ui_splash_create("2.9", UI_SRC_VML));
    run(800);
    shot("1_man_chao"); hold(15);

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_screen_load_anim(scr, LV_SCR_LOAD_ANIM_FADE_IN, 300, 0, true);
    dashboard_create(scr);
    ui_set_mode(UI_MODE_NIGHT);
    ui_set_source(UI_SRC_VML);
    ui_set_time(22, 55, 4);
    ui_set_date(26, 11);
    ui_set_clock_synced(false);
    run(500);
    shot("2_cho_ket_noi"); hold(10);
    ui_set_phone(true);
    run(300);
    shot("3_da_ket_noi"); hold(10);

    ui_set_signal(true);
    ui_set_waze(true);
    ui_set_speed(-1);
    ui_set_keep_on(true);
    ui_set_speed_limit(50);
    ui_alert_t nx = {8, 400, -1}, cam = {3, 250, 0};
#define NAV(m) do { ui_set_nav_icon(&arr_d); ui_set_nav(true, 3, (m), 0, "Mai Chí Thọ", 0); } while (0)
#define NONAV() do { ui_set_nav(false, 0, -1, 0, "", 0); ui_set_nav_icon(NULL); } while (0)
#define NEXT() do { ui_set_alert_icon(&sign_d); ui_set_alerts(&nx, 1); } while (0)
#define CAM() do { ui_set_alert_icon(&cam_d); ui_set_alerts(&cam, 1); } while (0)
#define NOAL() do { ui_set_alerts(NULL, 0); ui_set_alert_icon(NULL); } while (0)
    NONAV(); NOAL(); run(500); shot("a_chi_bien_hien_tai"); hold(15);
    NEXT(); run(400); shot("b_khong_dd_bien_tiep"); hold(15);
    CAM(); run(400); shot("c_khong_dd_camera"); hold(15);
    NOAL(); NAV(450); run(400); shot("d_re_ten_duong"); hold(15);
    NEXT(); run(400); shot("e_re_bien_tiep"); hold(15);
    CAM(); run(400); shot("f_re_camera"); hold(15);
    NOAL(); ui_set_speed(42); run(600); shot("g_co_toc_do_re"); hold(15);
    NONAV(); ui_set_speed(58); run(600); shot("h_vuot_toc_do"); hold(15);
    ui_set_speed(-1); ui_set_mode(UI_MODE_DAY); NAV(300); NEXT(); run(500); shot("i_ban_ngay"); hold(15);
    ui_set_mode(UI_MODE_NIGHT); ui_set_speed(-1); NONAV();
    ui_set_alert_text("Biển tốc độ tiếp theo"); NEXT(); run(400); shot("k_v10_bien_tiep"); hold(15);
    ui_set_alert_text("Camera phạt nguội"); CAM(); run(400); shot("l_v10_camera"); hold(15);
    { ui_alert_t tp = {3, 1200, 0}; ui_set_alert_text("Trạm BOT Long Phước 35.000đ"); ui_set_alert_icon(&cam_d); ui_set_alerts(&tp, 1); }
    run(400); shot("m_v10_tram_thu_phi"); hold(15);
    ui_set_mode(UI_MODE_DAY); run(400); shot("n_v10_tram_ban_ngay"); hold(15);
    ui_set_mode(UI_MODE_NIGHT); ui_set_alert_text(""); NOAL(); run(400); shot("o_v10_cho_bien_bao"); hold(15);
    ui_info("LOG VML (1834 bản ghi, 3 lần bật). Chạm để tắt\nGói ngắn: 1520 lần đổi, 61 giá trị cuối khác nhau\n b1 86..86  b2 A0..A4  b3 0..72\n Cuối: 42 40 37 33 28 22 15 9 4 0 0 0\nGói biển 29B: 14 lần, biển: 50 60 80 60 50 40\nChỉ dẫn: 230  Nối: 9  Ngắt: 8", 30000); run(300); shot("j_tom_tat_log");
    ui_info("", 1); run(50); ui_set_mode(UI_MODE_NIGHT); ui_set_vml_debug("14:42 15:7"); NOAL(); NEXT(); run(400); shot("q_v11_do_byte"); NAV(300); run(400); shot("r_v11_do_byte_dd"); ui_set_vml_debug(""); hold(15);
    ui_info("LOG VML (412 bản ghi, 2 lần bật). Chạm để tắt\nGói biển 29B: 6 lần, biển: 50 60 80 60\nChỉ dẫn: 58  Nối: 3  Ngắt: 2\nChữ: 9 dòng, cuối:\n 812 CB 1200m Trạm BOT Long Phước 35.000đ\n 934 CB 400m Camera phạt nguội\n 1011 RE 300m Mai Chí Thọ\n 1102 LA 4102 30 A55A37C3...", 30000); run(300); shot("p_v10_log_co_chu");
    /* ===== v12: mo phong chay xe (video) ===== */
    ui_info("", 1); run(50);
    printf("V12_START %d\n", frame_no);
    ui_set_mode(UI_MODE_NIGHT); ui_set_vml_debug(""); NONAV(); NOAL(); ui_set_speed(-1); ui_set_speed_limit(50);
    ui_set_alert_text(""); run(300); shot("s_v12_dung_yen"); hold(10);
    {   /* xe chay: bien tiep 60 dem nguoc moi giay, toc do uoc tinh hien ra sau ~3 s */
        int sp[] = {-1, -1, -1, 28, 33, 38, 42, 46, 49, 52, 54, 55, 53, 50, 47, 45, 44, 44};
        int m = 400;
        ui_set_alert_icon(&sign_d);
        for (int i = 0; i < 18; i++) {
            ui_alert_t a = {8, m, -1}; ui_set_alerts(&a, 1);
            ui_set_speed(sp[i]); run(100);
            if (i == 6) shot("t_v12_toc_do_uoc_tinh");
            if (i == 10) shot("u_v12_vuot_bien");
            hold(9);
            m -= sp[i] > 0 ? sp[i] * 10 / 36 : 5; if (m < 0) m = 0;
        }
    }
    ui_set_speed_limit(60); NOAL(); run(200); hold(8);
    {   /* chi dan re (anh mau) + ten duong sap re o dong tren, met tu tru dan */
        ui_set_nav_icon(&carr_d);
        int m = 320;
        for (int i = 0; i < 22; i++) {
            ui_set_nav(true, 3, m, 0, "Võ Nguyên Giáp", 0); ui_set_speed(40 - (i > 14 ? (i - 14) * 4 : 0)); run(100);
            if (i == 4) shot("v_v12_re_mau_ten_duong");
            hold(9);
            m -= 11; if (m < 10) m = 10;
        }
    }
    NONAV(); run(200); hold(6);
    ui_set_speed(-1); run(300); shot("w_v12_mat_toc_do"); hold(12);
    printf("V12_END %d\n", frame_no);
    /* ===== v16: bo cuc moi (anh chot 30/11): trai toc do | phai bien; dan duong: phai tren mui ten nen den, duoi bien ===== */
    ui_info("", 1); run(50); ui_set_mode(UI_MODE_NIGHT); ui_set_clock_synced(false);
    { ui_alert_t n6 = {8, 360, -1}, n12 = {8, 850, -1}, n8 = {8, 420, -1};
    NOAL(); ui_set_nav_icon(NULL); ui_set_nav(false, 0, -1, 0, "Nguyễn Văn Linh", 0); ui_set_speed_limit(50); ui_set_speed(42); run(400); shot("v16_1_khong_dd");
    ui_set_alert_icon(&sign_d); ui_set_alerts(&n6, 1); run(400); shot("v16_2_khong_dd_sap_doi_bien");
    NOAL(); ui_set_nav_icon(&carr_d); ui_set_nav(true, 3, 280, 0, "Võ Văn Kiệt", 0); ui_set_speed(38); run(400); shot("v16_3_dan_duong");
    ui_set_alert_icon(&sign_d); ui_set_alerts(&n6, 1); ui_set_speed(54); run(400); shot("v16_4_dan_duong_sap_doi_bien");
    NOAL(); ui_set_nav_icon(NULL); ui_set_nav(false, 0, -1, 0, "C.T TP.HCM - Long Thành - Dầu Giây", 0); ui_set_speed_limit(100); ui_set_speed(96);
    ui_set_alert_icon(&sign_d); ui_set_alerts(&n12, 1); run(400); shot("v16_5_cao_toc");
    NOAL(); ui_set_nav_icon(&carr_d); ui_set_nav(true, 2, 650, 0, "EXIT Long Thành", 0); ui_set_speed(88); ui_set_speed_limit(80); run(400); shot("v16_6_loi_ra");
    ui_set_mode(UI_MODE_DAY); ui_set_nav(true, 3, 280, 0, "Võ Văn Kiệt", 0); ui_set_speed(38); ui_set_speed_limit(50); ui_set_alert_icon(&sign_d); ui_set_alerts(&n8, 1); run(400); shot("v16_7_ban_ngay");
    ui_set_mode(UI_MODE_NIGHT); NOAL(); NONAV(); ui_set_speed(-1); ui_set_speed_limit(50); run(400); shot("v16_8_chua_do");
    ui_set_mode(UI_MODE_DAY); NOAL(); ui_set_nav_icon(NULL); ui_set_nav(false, 0, -1, 0, "Nguyễn Văn Linh", 0); ui_set_speed_limit(50); ui_set_speed(42); run(400); shot("v16d_1_khong_dd");
    ui_set_alert_icon(&sign_d); ui_set_alerts(&n6, 1); run(400); shot("v16d_2_khong_dd_sap_doi_bien");
    NOAL(); ui_set_nav_icon(&carr_d); ui_set_nav(true, 3, 280, 0, "Võ Văn Kiệt", 0); ui_set_speed(38); run(400); shot("v16d_3_dan_duong");
    ui_set_alert_icon(&sign_d); ui_set_alerts(&n6, 1); ui_set_speed(54); run(400); shot("v16d_4_dan_duong_sap_doi_bien");
    NOAL(); ui_set_nav_icon(NULL); ui_set_nav(false, 0, -1, 0, "C.T TP.HCM - Long Thành - Dầu Giây", 0); ui_set_speed_limit(100); ui_set_speed(96);
    ui_set_alert_icon(&sign_d); ui_set_alerts(&n12, 1); run(400); shot("v16d_5_cao_toc");
    NOAL(); ui_set_nav_icon(&carr_d); ui_set_nav(true, 2, 650, 0, "EXIT Long Thành", 0); ui_set_speed(88); ui_set_speed_limit(80); run(400); shot("v16d_6_loi_ra");
    { static const int tt[] = {1, 2, 3, 4, 5, 6, 7, 8, 10, 17}; static const char *tn[] = {"di_thang", "re_trai", "re_phai", "cheo_trai", "cheo_phai", "gat_trai", "gat_phai", "quay_dau", "vong_xuyen", "den_noi"};
      NOAL(); ui_set_nav_icon(NULL); ui_set_speed(38); ui_set_speed_limit(50);
      for (int md = 0; md < 2; md++) { ui_set_mode(md ? UI_MODE_DAY : UI_MODE_NIGHT);
        for (int i = 0; i < 10; i++) { char nm[48]; ui_set_nav(true, tt[i], 280, 0, "Võ Văn Kiệt", 0); run(300); snprintf(nm, sizeof nm, "v16t_%c_%02d_%s", md ? 'n' : 'd', i, tn[i]); shot(nm); } } }
    ui_set_mode(UI_MODE_NIGHT); }
    /* ===== v15: man kiem tra GPS (giu 3 s o toc do) ===== */
    ui_info("KIỂM TRA GPS (chạm để tắt)\nChưa nhận byte nào từ module.\nKiểm tra dây: TX module -> IO35 (giắc P3),\nVCC -> 3.3V, GND -> GND.", 30000); run(300); shot("x_v15_gps_chua_co_module");
    ui_info("KIỂM TRA GPS (chạm để tắt)\nDữ liệu: 482 byte/s, 2140 câu NMEA\nVệ tinh: 3   HDOP: 4.8\nCHƯA BẮT ĐƯỢC VỊ TRÍ (chưa Fix)\nĐể chỗ thoáng, lần đầu 30 s - vài phút.\nĐèn module chớp mỗi giây = đã Fix.", 30000); run(300); shot("y_v15_gps_chua_fix");
    ui_info("KIỂM TRA GPS (chạm để tắt)\nDữ liệu: 486 byte/s, 2532 câu NMEA\nVệ tinh: 9   HDOP: 0.9\nĐÃ FIX\nTốc độ: 42 km/h   Hướng: 84°\n10.76872, 106.69280\nGiờ GPS: 09:42:17  30/11/2026", 30000); run(300); shot("z_v15_gps_da_fix");
    ui_info("", 1); run(50); ui_set_speed_limit(50); NOAL(); NONAV(); ui_set_speed(42); ui_set_time(9, 42, 1); run(400); shot("zz_v15_toc_do_gps");
    { lv_mem_monitor_t mm; lv_mem_monitor(&mm); printf("LVGL mem: tong %u, dung max %u, phan manh %u%%\n", (unsigned)mm.total_size, (unsigned)mm.max_used, mm.frag_pct); }
    return 0;
}
