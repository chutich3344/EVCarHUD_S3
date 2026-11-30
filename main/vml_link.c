/* Ban 2.8 VML: HUD gia lam HUD VietMap H1V qua Bluetooth thuong (SPP) de app VietMap Live gui chi dan.
 *
 * Giao thuc (giai tu goi that, xem vietmap-hud-test trong repo EVCarHUD_P4):
 *   khung: A5 5A 37 C3 | do dai BE32 (tong = do dai + 8) | ... | lenh o byte 12-13 | ... | 8 byte duoi
 *   0E 00 (khung 22 byte): app hoi thong tin may -> tra nguyen van chuoi H1V 110 byte
 *   40 FE: chi dan. BE32 do dai anh o byte 14; = 1 thi byte 18 = 1 (khong anh), nguoc lai JPEG 60x60 (FFD8..FFD9);
 *          sau anh: met BE32 + 1 byte do dai nhan + nhan UTF-8.
 *          Nhan "Tốc độ tiếp theo" = bien toc do ke tiep (anh la bien); anh xanh duong = mui ten re (nhan = ten duong);
 *          anh khac = canh bao (camera...). Goi chi co chu cung ten duong = cap nhat met.
 * Anh mui ten -> mat na A8 (giao dien to theo mau chu); bien / canh bao -> RGB565 60x60 hien o o duoi. */
#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_spp_api.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "esp_partition.h"
#include "esp_ota_ops.h"
#include "esp_attr.h"
#include <stdlib.h>
#include <stdarg.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "rom/tjpgd.h"

#include "board.h"
#include "dashboard.h"
#include "vml_link.h"
#include "gps.h"
#include "src_arb.h"
#include "crash.h"
#include "sdlog.h"
#include "ble_bd.h"
#include "dashboard_hlp.h"

/* 30/11 ban gop: VML chi ve len man khi DANG GIU HUD (src_arb.c); khong giu thi van theo doi trang thai (re, bien...)
 * de duoc giu lai thi ve lai ngay (vml_repaint). Cac ham ui_* duoi day bi chan khi VML khong giu HUD. */
static bool vml_own(void) { return arb_owner() == UI_SRC_VML; }
#define ui_set_nav(...) do { if (vml_own()) ui_set_nav(__VA_ARGS__); } while (0)
#define ui_set_nav_icon(...) do { if (vml_own()) ui_set_nav_icon(__VA_ARGS__); } while (0)
#define ui_set_alerts(...) do { if (vml_own()) ui_set_alerts(__VA_ARGS__); } while (0)
#define ui_set_alert_text(...) do { if (vml_own()) ui_set_alert_text(__VA_ARGS__); } while (0)
#define ui_set_alert_icon(...) do { if (vml_own()) ui_set_alert_icon(__VA_ARGS__); } while (0)
#define ui_set_speed_limit(...) do { if (vml_own()) ui_set_speed_limit(__VA_ARGS__); } while (0)
#define ui_set_limit_icon(...) do { if (vml_own()) ui_set_limit_icon(__VA_ARGS__); } while (0)
#define ui_set_keep_on(...) do { if (vml_own()) ui_set_keep_on(__VA_ARGS__); } while (0)
#define ui_set_signal(...) do { if (vml_own()) ui_set_signal(__VA_ARGS__); } while (0)
#define ui_set_waze(...) do { if (vml_own()) ui_set_waze(__VA_ARGS__); } while (0)
#define ui_set_phone(...) do { if (vml_own()) ui_set_phone(__VA_ARGS__); } while (0)
#define ui_set_speed(...) do { if (vml_own()) ui_set_speed(__VA_ARGS__); } while (0)
static volatile bool s_repaint;

static const char *TAG = "vml";
static void log_rec(uint8_t type, uint8_t a, uint8_t b, uint8_t c);
static void log_txt(const char *fmt, ...);

#define IMG 60
#define PKT_MAX 8192
/* VML chi gui goi khi co thay doi (dung den do co the im ca phut) -> giu lau, chi an khi qua lau khong cap nhat */
/* 27/11: dung yen (trong nha) VML khong gui gi them -> 2 phut la an mat chi dan; giu 10 phut */
#define TURN_MS 600000
#define SIGN_MS 300000
#define WARN_MS 20000
#define VML_SHOW_LIMIT 1     /* goi 0101 byte 20 = bien hien tai (27/11: mau 1 khop 50, anh cho chay thu) */

static const char H1V_INFO[] =
    "\xA5\x5A\x37\xC3\x00\x00\x00\x66\x68\x05\x27\xB8\x0E"
    "MODEL:H1V,HW:1.6.4,FW:1.3.6,PROTOCOL:2.2.2, OBDV:H1_2.1.44C,"
    "COMPILE:Feb 27 2021-12:13:56"
    "\x00\xE6\xD4\x26\x3B\x71\x50\x41\x6C";
_Static_assert(sizeof(H1V_INFO) - 1 == 110, "chuoi H1V phai 110 byte");
static const char NEXT_LIMIT[] = "Tốc độ tiếp theo";

static StreamBufferHandle_t s_rx;
static volatile uint32_t s_handle;
static volatile int s_state;                 /* 0 chua len, 1 cho ket noi, 2 da noi, -1 loi */
static volatile bool s_open_evt, s_close_evt, s_auth_fail;
static int64_t s_lost_at;                    /* VML vua ngat: giu man 30 s cho no noi lai (VML hay ngat/noi lai) */
static int s_last_lim = -1, s_last_lim_shown = -1;
#define TURN_LOST_MS 60000                  /* v10: thoat VML (ngat > 1 phut) -> xoa mui ten re, giu bien */
#define GRACE_MS 600000                     /* 27/11: ngat lau 10 phut moi xoa (VML ngat/noi lai lien tuc, noi lai khong gui lai) */
static int s_conn_n, s_n0101, s_n40fe, s_n02ff;
static volatile int s_drop;
static int64_t s_last_rx;
/* v14: met/10 cho log, 999999 (VML: "khong co") -> 0xFFFF thay vi tran so (344630) */
#define M10(m) ((m) / 10 > 0xFFFF ? 0xFFFF : (m) / 10)
/* v14: su kien Bluetooth tu luong BT -> hang doi nho, vml_task ghi log (khong ghi flash trong callback BT) */
static volatile uint32_t s_btq[16];
static volatile uint8_t s_btq_w, s_btq_r;
static void bt_ev(uint8_t code, uint8_t d1, uint8_t d2)
{
    uint8_t w = s_btq_w;
    if ((uint8_t)(w + 1 - s_btq_r) > 16) return;
    s_btq[w % 16] = code | d1 << 8 | d2 << 16;
    s_btq_w = w + 1;
}
static volatile int s_acl_try;               /* v14: so lan dien thoai noi ACL ma chua mo SPP (tu luc ngat) */
static volatile int64_t s_acl_first;
static volatile int s_auth_fail_n;
static volatile bool s_auth_reset;
static volatile int64_t s_acl_wait;        /* v15: luc dien thoai noi ACL ma chua mo SPP (0 = khong) */          /* v15: ghep doi loi 2 lan -> xoa khoa + khoi dong lai (nhu anh rut dien) */

/* ---------- anh ---------- */
static uint16_t *s_work;                     /* RGB565 60x60 vua giai ma */
static uint8_t *s_nav_px;                    /* A8 */
static uint16_t *s_sign_px, *s_warn_px, *s_lim_px;
static lv_image_dsc_t s_nav_dsc, s_sign_dsc, s_warn_dsc, s_lim_dsc;
#define JD_POOL 8192                 /* ROM tjpgd: 3100 la toi thieu; bang Huffman lon can hon */
static uint8_t *s_jd_pool;

typedef struct { const uint8_t *p; size_t n, pos; } jsrc_t;

static unsigned int jd_in(JDEC *jd, uint8_t *buf, unsigned int n)
{
    jsrc_t *s = (jsrc_t *)jd->device;
    if (s->pos + n > s->n) n = s->n - s->pos;
    if (buf) memcpy(buf, s->p + s->pos, n);
    s->pos += n;
    return n;
}

static unsigned int jd_out(JDEC *jd, void *bmp, JRECT *r)
{
    const uint8_t *px = (const uint8_t *)bmp;           /* ROM tjpgd: RGB888 */
    for (int y = r->top; y <= r->bottom; y++)
        for (int x = r->left; x <= r->right; x++, px += 3)
            if (x < IMG && y < IMG)
                s_work[y * IMG + x] = (uint16_t)(((px[0] & 0xF8) << 8) | ((px[1] & 0xFC) << 3) | (px[2] >> 3));
    return 1;
}

static bool decode(const uint8_t *jpg, size_t n)
{
    if (!s_work || !s_jd_pool) return false;
    JDEC jd;
    jsrc_t src = {jpg, n, 0};
    JRESULT r = jd_prepare(&jd, jd_in, s_jd_pool, JD_POOL, &src);
    if (r != JDR_OK) {
        ESP_LOGW(TAG, "JPEG prepare loi %d", r);
        return false;
    }
    if (jd.width != IMG || jd.height != IMG) ESP_LOGW(TAG, "JPEG %ux%u (khong phai 60x60)", jd.width, jd.height);
    memset(s_work, 0, IMG * IMG * 2);
    r = jd_decomp(&jd, jd_out, 0);
    if (r != JDR_OK) ESP_LOGW(TAG, "JPEG decomp loi %d", r);
    return r == JDR_OK;
}

/* Mui ten re la mau xanh duong (anh that cua VML); dem diem xanh / do nhu ban test V5 */
static bool is_arrow(void)
{
    unsigned blue = 0, red = 0;
    for (int i = 0; i < IMG * IMG; i++) {
        uint16_t c = s_work[i];
        int r = ((c >> 11) & 31) * 2, g = (c >> 5) & 63, b = (c & 31) * 2;
        if (b > 30 && b > r + 15 && b > g + 4) ++blue;
        if (r > 30 && r > b + 15 && r > g + 15) ++red;
    }
    return blue >= 60 && red < 30;
}

static void to_mask(void)
{
    for (int i = 0; i < IMG * IMG; i++) {
        uint16_t c = s_work[i];
        int r = ((c >> 11) & 31) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
        int a = b - (r > g ? r : g);                     /* do "xanh duong": nen den / trang deu ra 0 */
        if (a < 0) a = 0;
        a = a * 2;
        s_nav_px[i] = (uint8_t)(a > 255 ? 255 : a);
    }
}

/* Bien tron: RGB565 + mat na A8 hinh tron (bo goc nen cua anh JPEG) */
static void round_mask(uint16_t *px)
{
    uint8_t *a = (uint8_t *)(px + IMG * IMG);
    for (int y = 0; y < IMG; y++)
        for (int x = 0; x < IMG; x++) {
            float dx = x + 0.5f - IMG / 2.0f, dy = y + 0.5f - IMG / 2.0f;
            float d = IMG / 2.0f - __builtin_sqrtf(dx * dx + dy * dy);   /* > 0: trong vong tron */
            a[y * IMG + x] = d >= 1 ? 255 : d <= 0 ? 0 : (uint8_t)(d * 255);
        }
}

/* v12: anh re VML khong phai luc nao cung xanh (28/11: 74/82 bi xep nham canh bao). Giu nguyen mau anh,
 * nen (mau trung binh 4 goc) thanh trong suot -> RGB565A8 vao s_warn_px (60x60x3). */
static void to_color_turn(uint16_t *dst)
{
    int br = 0, bg = 0, bb = 0;
    const int cn[4] = {0, IMG - 1, IMG * (IMG - 1), IMG * IMG - 1};
    for (int i = 0; i < 4; i++) {
        uint16_t c = s_work[cn[i]];
        br += (c >> 11) & 31; bg += (c >> 5) & 63; bb += c & 31;
    }
    br /= 4; bg /= 4; bb /= 4;
    uint8_t *a = (uint8_t *)(dst + IMG * IMG);
    for (int i = 0; i < IMG * IMG; i++) {
        uint16_t c = s_work[i];
        int dr = (((c >> 11) & 31) - br) * 8, dg = (((c >> 5) & 63) - bg) * 4, db = ((c & 31) - bb) * 8;
        int d = (dr < 0 ? -dr : dr) + (dg < 0 ? -dg : dg) + (db < 0 ? -db : db);
        int al = (d - 24) * 4;
        a[i] = (uint8_t)(al < 0 ? 0 : al > 255 ? 255 : al);
        dst[i] = c;
    }
}

static void dsc_init(lv_image_dsc_t *d, void *px, lv_color_format_t cf, int bpp)
{
    memset(d, 0, sizeof *d);
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = cf;
    d->header.w = IMG;
    d->header.h = IMG;
    d->header.stride = IMG * (cf == LV_COLOR_FORMAT_RGB565A8 ? 2 : bpp);
    d->data_size = IMG * IMG * bpp;
    d->data = px;
}

/* ---------- trang thai chi dan ---------- */
static bool s_turn, s_sign, s_warn, s_lim, s_data;
static int s_turn_code = 3;
static uint32_t s_turn_m, s_sign_m, s_warn_m, s_sign_min;
static int64_t s_turn_at, s_sign_at, s_warn_at, s_cur_at;
static bool s_cur;                           /* dang co goi bien hien tai (0101): giu man chay ca khi khong dan duong */
static char s_street[96], s_last_text[96], s_warn_txt[96];
static const lv_image_dsc_t *s_nav_icon;     /* anh re dang dung (ve lai khi VML duoc giu HUD lai) */

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* ---------- v12: toc do uoc tinh tu khoang cach dem nguoc ----------
 * 28/11 log: VML gui moi giay (khi xe chay) (0) goi 0101 29B byte 14..15 = BE16 met dem nguoc (0x86A0 = khong co),
 * (1) "Toc do tiep theo" met (buoc 10 m). Toc do = met giam / thoi gian, cua so 2,5..8 s. */
typedef struct { int64_t t[8]; int32_t m[8]; int n; } ctr_t;
static ctr_t s_cd[2];
static int s_spd = -1, s_spd_src;
static int64_t s_spd_at, s_cd0_at;
static uint32_t s_turn_disp;                 /* met re dang hien (tu tru dan theo toc do) */
static int64_t s_tick_at;

static void cd_reset(int k) { s_cd[k].n = 0; }

static void cd_feed(int k, int32_t m, int64_t t)
{
    ctr_t *c = &s_cd[k];
    if (c->n) {
        int l = (c->n - 1) % 8;
        if (m > c->m[l] + 30 || t - c->t[l] > 4000) c->n = 0;          /* muc tieu moi / dut quang */
        else if (t - c->t[l] < 600) return;                           /* cung giay */
    }
    c->t[c->n % 8] = t;
    c->m[c->n % 8] = m;
    c->n++;
    if (k == 0) s_cd0_at = t;
    if (k == 1 && t - s_cd0_at < 2500) return;                        /* uu tien nguon 1 m */
    for (int i = c->n > 8 ? c->n - 8 : 0; i < c->n - 1; i++) {        /* mau cu nhat trong cua so */
        int j = i % 8;
        int64_t dt = t - c->t[j];
        if (dt < 2500 || dt > 8000) continue;
        int v = (int)((c->m[j] - m) * 3600 / dt);                      /* km/h */
        if (v < 0 || v > 200) return;
        int g;
        if (gps_speed(&g)) return;                                    /* v15: co GPS thi bo uoc tinh tu met */
        s_spd = v;
        s_spd_src = k;
        s_spd_at = t;
        ui_set_speed(v);                                              /* goi trong khoa UI */
        return;
    }
}

/* ---------- v12: luu anh mau (re, goi 0300) vao vung thu 3 de doc qua USB ---------- */
static void img_save(uint8_t c1, uint8_t c2, const uint8_t *d, size_t n);

static void push_alerts(void)                /* goi trong khoa UI */
{
    ui_alert_t a;
    if (s_warn) {
        a = (ui_alert_t){3, (int)s_warn_m, 0};
        ui_set_alert_text(s_warn_txt);
        ui_set_alert_icon(&s_warn_dsc);
        ui_set_alerts(&a, 1);
    } else if (s_sign) {
        a = (ui_alert_t){8, (int)s_sign_m, -1};
        ui_set_alert_text("Biển tốc độ tiếp theo");
        ui_set_alert_icon(&s_sign_dsc);
        ui_set_alerts(&a, 1);
    } else {
        ui_set_alerts(NULL, 0);
        ui_set_alert_text("");
        ui_set_alert_icon(NULL);
    }
}

static void push_live(void)
{
    bool live = s_turn || s_sign || s_warn || s_cur;
    if (live && !s_data) {
        s_data = true;
        ui_set_signal(true);
        ui_set_waze(true);
        ui_set_speed(-1);
    }
    (void)live;
    ui_set_keep_on(s_handle != 0 || s_lost_at != 0);                 /* app dang noi: luon o man chay (bien hien tai / cho chi dan) */
}

/* Bien vua qua (con <= 60 m roi het) thanh bien hien tai, thay vong so ben trai */
static void promote_sign(void)
{
    if (!s_sign || s_sign_min > 60 || !s_lim_px) return;
    memcpy(s_lim_px, s_sign_px, IMG * IMG * 2);
    s_lim = true;
    ui_set_limit_icon(&s_lim_dsc);
}

static void hexlog(const char *tag, const uint8_t *d, size_t n)
{
    char line[3 * 32 + 1];
    ESP_LOGI(TAG, "%s %u byte", tag, (unsigned)n);
    for (size_t i = 0; i < n; i += 32) {
        size_t k = n - i < 32 ? n - i : 32, o = 0;
        for (size_t j = 0; j < k; j++) o += snprintf(line + o, sizeof line - o, "%02X ", d[i + j]);
        ESP_LOGI(TAG, "  %s", line);
    }
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void on_guidance(const uint8_t *p, size_t size)
{
    if (size < 32) return;
    size_t end = size - 8, meta = 19;
    uint32_t len = be32(p + 14);
    const uint8_t *jpg = NULL;
    if (len != 1) {
        if (len < 4 || len > end - 18) return;
        meta = 18 + len;
        if (p[18] != 0xFF || p[19] != 0xD8 || p[meta - 2] != 0xFF || p[meta - 1] != 0xD9) return;
        jpg = p + 18;
    } else if (p[18] != 1) {
        return;
    }
    if (end - meta < 5) return;
    uint32_t m = be32(p + meta);
    size_t ln = p[meta + 4];
    if (m == UINT32_MAX || !ln || ln > end - meta - 5) return;
    char label[96];
    size_t cl = ln < sizeof label - 1 ? ln : sizeof label - 1;
    memcpy(label, p + meta + 5, cl);
    label[cl] = 0;
    bool next_limit = ln == sizeof NEXT_LIMIT - 1 && memcmp(label, NEXT_LIMIT, ln) == 0;
    bool ok_img = jpg && decode(jpg, len);
    if (jpg && !ok_img) ESP_LOGW(TAG, "anh loi (%u byte)", (unsigned)len);
    int64_t t = now_ms();

    board_ui_lock();
    if (next_limit) {
        ESP_LOGI(TAG, "BIEN tiep %u m", (unsigned)m);
        log_rec(5, 2, (uint8_t)(M10(m) >> 8), (uint8_t)M10(m));
        if (ok_img) memcpy(s_sign_px, s_work, IMG * IMG * 2);
        if (!s_sign || m > s_sign_m + 200) s_sign_min = m;     /* bien moi */
        if (m < s_sign_min) s_sign_min = m;
        if (ok_img || s_sign) {
            s_sign = true;
            s_sign_m = m;
            s_sign_at = t;
        }
        if (m < 100000) cd_feed(1, (int32_t)m, t);
    } else if (ok_img) {                                     /* v12: moi anh kem nhan (khong phai bien tiep) = chi dan re */
        bool blue = is_arrow();
        ESP_LOGI(TAG, "RE %u m | %s%s", (unsigned)m, label, blue ? "" : " (anh mau)");
        log_rec(5, 1, (uint8_t)(M10(m) >> 8), (uint8_t)M10(m));
        if (strcmp(label, s_street)) {
            log_txt("RE %um %s%s", (unsigned)m, label, blue ? "" : " *");
            img_save(0x40, 0xFE, jpg, len);
        }
        if (blue) to_mask();
        else to_color_turn(s_warn_px);
        snprintf(s_street, sizeof s_street, "%s", label);
        s_turn = true;
        s_turn_m = m > 100000 ? 0 : m;
        s_turn_disp = s_turn_m;
        s_turn_at = t;
        s_turn_code = 3;
        s_nav_icon = blue ? &s_nav_dsc : &s_warn_dsc;
        ui_set_nav_icon(s_nav_icon);
        ui_set_nav(true, 3, m > 100000 ? -1 : (int)m, 0, s_street, 0);
    } else if (0) {
        ESP_LOGI(TAG, "CANH BAO %u m | %s", (unsigned)m, label);
        log_rec(5, 3, (uint8_t)(M10(m) >> 8), (uint8_t)M10(m));
        hexlog("anh canh bao", p, size > 512 ? 512 : size);
        memcpy(s_warn_px, s_work, IMG * IMG * 2);
        s_warn = true;
        s_warn_m = m;
        s_warn_at = t;
        snprintf(s_warn_txt, sizeof s_warn_txt, "%s", label);
        if (strcmp(label, s_last_text)) {
            snprintf(s_last_text, sizeof s_last_text, "%s", label);
            log_txt("CB %um %s", (unsigned)m, label);
            if (s_turn) ui_toast(label);      /* v10: khong dan duong -> chu da o the canh bao, khong toast */
        }
    } else if (jpg && !ok_img) {                              /* anh hong (khong giai duoc): van hien re + ten duong */
        ESP_LOGI(TAG, "RE (anh loi) %u m | %s", (unsigned)m, label);
        hexlog("anh loi", p, size > 256 ? 256 : size);
        snprintf(s_street, sizeof s_street, "%s", label);
        s_turn = true;
        s_turn_m = m;
        s_turn_at = t;
        s_nav_icon = NULL;
        ui_set_nav_icon(NULL);
        s_turn_code = 1;
        ui_set_nav(true, 1, (int)m, 0, s_street, 0);
    } else if (s_turn && !strcmp(label, s_street)) {          /* chi co chu, cung duong: cap nhat met */
        s_turn_m = m;
        s_turn_disp = m;
        s_turn_at = t;
        ui_set_nav(true, s_turn_code, (int)m, 0, s_street, 0);
    } else {
        ESP_LOGI(TAG, "CHU %u m | %s", (unsigned)m, label);
        if (strcmp(label, s_last_text)) {
            log_txt("CHU %um %s", (unsigned)m, label);
            snprintf(s_last_text, sizeof s_last_text, "%s", label);
            ui_toast(label);
        }
    }
    push_alerts();
    push_live();
    board_ui_unlock();
}

static void tick_speed(void)                  /* moi vong vml_task: het han toc do, tru dan met re */
{
    int64_t t = now_ms(), dt = s_tick_at ? t - s_tick_at : 0;
    s_tick_at = t;
    {                                            /* v14: log toc do moi 5 s hoac doi >= 3 km/h (loai 7) */
        static int64_t at;
        static int last = -2;
        if (t - at >= 5000 || (s_spd >= 0) != (last >= 0) || (s_spd >= 0 && abs(s_spd - last) >= 3)) {
            if (s_spd != last || t - at >= 5000) log_rec(7, s_spd < 0 ? 255 : (uint8_t)s_spd, s_spd < 0 ? 0 : (uint8_t)(s_spd_src + 1), 0);
            at = t;
            last = s_spd;
        }
    }
    {                                            /* v15: toc do GPS (module rieng) uu tien, cap nhat moi giay */
        static int64_t gat;
        int g;
        if (t - gat >= 500 && gps_speed(&g)) {
            gat = t;
            if (g != s_spd || s_spd_src != 2) {
                board_ui_lock();
                ui_set_speed_gps(g);                 /* ban gop: GPS luon uu tien, ke ca khi Waze / GOFA giu HUD */
                board_ui_unlock();
            }
            s_spd = g;
            s_spd_src = 2;
            s_spd_at = t;
        }
    }
    /* v14: nguon met bien tiep buoc 10 m: di cham (< 12 km/h) mat > 3 s moi doi -> giu 6 s cho do nhap nhay "--" */
    if (s_spd >= 0 && t - s_spd_at > (s_spd_src == 1 ? 6000 : 3000)) {   /* GPS: 3 s khong co Fix */
        int was = s_spd_src;
        s_spd = -1;
        board_ui_lock();
        if (was == 2) ui_set_speed_gps(-1);
        else ui_set_speed(-1);                   /* mat toc do: ve giao dien bien to */
        board_ui_unlock();
    }
    if (s_turn && s_spd > 0 && s_turn_disp > 0 && dt > 0 && dt < 2000) {
        static uint32_t acc, shown;
        acc += (uint32_t)(s_spd * dt / 3.6f);       /* mm */
        uint32_t d = acc / 1000;
        if (!d) return;
        acc -= d * 1000;
        s_turn_disp = s_turn_disp > d ? s_turn_disp - d : 0;
        if (shown >= s_turn_disp + 10 || shown + 10 <= s_turn_disp || !s_turn_disp) {
            shown = s_turn_disp;
            board_ui_lock();
            ui_set_nav(true, s_turn_code, (int)s_turn_disp, 0, s_street, 0);
            board_ui_unlock();
        }
    }
}

static void expire(void)
{
    int64_t t = now_ms();
    bool ch = false;
    if (!(s_turn && t - s_turn_at > TURN_MS) && !(s_sign && t - s_sign_at > SIGN_MS) && !(s_warn && t - s_warn_at > WARN_MS)
        && !(s_turn && s_turn_disp <= 30 && t - s_turn_at > 15000) && !(s_sign && s_sign_m <= 30 && t - s_sign_at > 8000))
        return;
    board_ui_lock();
    if (s_turn && t - s_turn_at > TURN_MS) {
        s_turn = false;
        ui_set_nav(false, 0, -1, 0, s_street, 0);
        ui_set_nav_icon(NULL);
        ui_toast("Ẩn chỉ dẫn: 10 phút không cập nhật");
        ch = true;
    }
    if (s_turn && s_turn_disp <= 30 && t - s_turn_at > 15000) {     /* v9: da qua cho re (con <=30 m, 15 s khong cap nhat) */
        s_turn = false;
        ui_set_nav(false, 0, -1, 0, s_street, 0);
        ui_set_nav_icon(NULL);
        ch = true;
    }
    if (s_sign && s_sign_m <= 30 && t - s_sign_at > 8000) {      /* v9: da qua bien (VML khong bao "da qua"): thanh bien hien tai */
        promote_sign();
        s_sign = false;
        ch = true;
    }
    if (s_sign && t - s_sign_at > SIGN_MS) {
        promote_sign();
        s_sign = false;
        ch = true;
    }
    if (s_warn && t - s_warn_at > WARN_MS) {
        s_warn = false;
        ch = true;
    }
    if (ch) {
        push_alerts();
        push_live();
    }
    board_ui_unlock();
}

static void reset_all(void)
{
    board_ui_lock();
    s_turn = s_sign = s_warn = s_lim = s_data = s_cur = false;
    s_last_text[0] = 0;
    ui_toast("Mất VML quá 10 phút: xoá dữ liệu");
    ui_set_nav_icon(NULL);
    ui_set_alert_icon(NULL);
    ui_set_limit_icon(NULL);
    ui_set_keep_on(false);
    ui_set_signal(false);
    board_ui_unlock();
}

/* ---------- log tu dong vao flash (ban thu) ----------
 * Ban VML khong dung OTA qua BLE -> khe ota_1 trong. Ghi ban ghi 8 byte vao 64 KB dau khe ota_1:
 *   [loai][giay 24 bit][d0 d1 d2][0]   loai: 1 goi 0101 ngan (3 byte), 2 goi 0101 29 byte (byte 14,15,20),
 *   3 noi VML, 4 ngat, 5 chi dan (d0: 1 re / 2 bien tiep / 3 canh bao, d1d2 = met/10), 0x10 bat HUD (d0d1 = so lan).
 * Lan bat sau: hien tom tat len man (ui_info) de chup; day 3/4 thi xoa sau khi hien. */
#define LOG_SIZE 0x10000
#define SEC 0x1000
static const esp_partition_t *s_log_part;
static uint32_t s_log_off;

/* v14: log XOAY VONG theo sector 4 KB (truoc: day la dung ghi -> mat log cac chuyen sau).
 * Luon giu it nhat 1 sector trong phia truoc dau ghi: bat dau ghi vao sector S thi xoa sector S+1.
 * Tim dau ghi luc bat: sector trong E co sector truoc P co du lieu -> dau ghi = byte 0xFF dau tien trong P (hoac dau E).
 * Doc: cu nhat = sector co du lieu dau tien sau day sector trong. Ban ghi/chu khong bao gio co byte dau 0xFF. */
static bool sec_used(uint32_t base, int i)
{
    uint8_t c;
    return esp_partition_read(s_log_part, base + i * SEC, &c, 1) == ESP_OK && c != 0xFF;
}

/* tra ve vi tri dau ghi (0..size) trong vung [base, base+size); step = 8 (ban ghi) hoac 1 (chu) */
static uint32_t ring_head(uint32_t base, uint32_t size, int step)
{
    int ns = size / SEC, e = -1;
    for (int i = 0; i < ns; i++)
        if (!sec_used(base, i) && sec_used(base, (i + ns - 1) % ns)) { e = i; break; }
    if (e < 0) {
        if (!sec_used(base, 0)) return 0;                     /* trong het */
        esp_partition_erase_range(s_log_part, base, SEC);     /* day het (log cu khong xoay vong): bo sector cu nhat */
        return 0;
    }
    int pr = (e + ns - 1) % ns;
    uint8_t c[64];
    for (uint32_t o = 0; o < SEC; o += sizeof c) {
        if (esp_partition_read(s_log_part, base + pr * SEC + o, c, sizeof c) != ESP_OK) break;
        for (int i = 0; i < (int)sizeof c; i += step)
            if (c[i] == 0xFF) return pr * SEC + o + i;
    }
    return e * SEC;
}

/* sector cu nhat (dau doc) khi dau ghi o h */
static uint32_t ring_oldest(uint32_t base, uint32_t size, uint32_t h)
{
    int ns = size / SEC, s0 = (h / SEC + 1) % ns;
    for (int k = 0; k < ns; k++) {
        int i = (s0 + k) % ns;
        if (sec_used(base, i)) return i == (int)(h / SEC) ? h - h % SEC : i * SEC;
    }
    return h - h % SEC;
}

/* ghi n byte vao vong tai *off, xoa sector ke tiep moi khi buoc vao sector moi */
static bool ring_put(uint32_t base, uint32_t size, uint32_t *off, const void *d, size_t n)
{
    const uint8_t *p = d;
    while (n) {
        if (*off % SEC == 0) esp_partition_erase_range(s_log_part, base + (*off + SEC) % size, SEC);
        size_t k = SEC - *off % SEC;
        if (k > n) k = n;
        if (esp_partition_write(s_log_part, base + *off, p, k) != ESP_OK) return false;
        *off = (*off + k) % size;
        p += k;
        n -= k;
    }
    return true;
}

static void log_rec(uint8_t type, uint8_t a, uint8_t b, uint8_t c)
{
    sdlog_line("rec %u %u %u %u", type, a, b, c);
    if (!s_log_part) return;
    uint32_t t = (uint32_t)(esp_timer_get_time() / 1000000);
    uint8_t r[8] = {type, (uint8_t)(t >> 16), (uint8_t)(t >> 8), (uint8_t)t, a, b, c, 0};
    ring_put(0, LOG_SIZE, &s_log_off, r, 8);
}

/* v10: vung chu 64 KB ngay sau vung ban ghi: moi dong "giay noi-dung\n" (nhan canh bao / camera / tram thu phi, goi la) */
#define TXT_SIZE 0x10000
static uint32_t s_txt_off;
static int s_txt_lines;

static void log_txt(const char *fmt, ...)
{
    if (!s_log_part) return;
    char b[200];
    int o = snprintf(b, sizeof b, "%u ", (unsigned)(esp_timer_get_time() / 1000000));
    va_list ap;
    va_start(ap, fmt);
    o += vsnprintf(b + o, sizeof b - o, fmt, ap);
    va_end(ap);
    if (o > (int)sizeof b - 2) o = sizeof b - 2;
    b[o++] = '\n';
    if (ring_put(LOG_SIZE, TXT_SIZE, &s_txt_off, b, o)) ++s_txt_lines;
    b[o - 1] = 0;
    const char *sp = strchr(b, ' ');
    sdlog_line("%s", sp ? sp + 1 : b);                /* 30/11: chep sang the nho */
}

/* Doc vung chu (vong): tim dau ghi, dem dong, lay toi da 4 dong cuoi. */
static void txt_scan(char *tail, size_t tn)
{
    tail[0] = 0;
    s_txt_lines = 0;
    s_txt_off = ring_head(LOG_SIZE, TXT_SIZE, 1);
    uint32_t o0 = ring_oldest(LOG_SIZE, TXT_SIZE, s_txt_off);
    uint32_t len = (s_txt_off + TXT_SIZE - o0) % TXT_SIZE;
    if (!len && s_txt_off != o0) len = TXT_SIZE;
    uint8_t c[256];
    int lines = 0;
    for (uint32_t i = 0; i < len; i += sizeof c) {            /* o0 chia het 4 KB -> khuc 256 byte khong vat qua cuoi vung */
        uint32_t k = len - i < sizeof c ? len - i : sizeof c;
        if (esp_partition_read(s_log_part, LOG_SIZE + (o0 + i) % TXT_SIZE, c, k) != ESP_OK) break;
        for (uint32_t j = 0; j < k; j++) lines += c[j] == '\n';
    }
    s_txt_lines = lines;
    if (!lines) return;
    /* 4 dong cuoi: doc 240 byte truoc dau ghi */
    char t[241];
    uint32_t n = len < 240 ? len : 240;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t ch;
        esp_partition_read(s_log_part, LOG_SIZE + (s_txt_off + TXT_SIZE - n + i) % TXT_SIZE, &ch, 1);
        t[i] = (char)ch;
    }
    t[n] = 0;
    char *l[5];
    int nl = 0;
    char *q = t;
    if (n == 240) { char *z = strchr(t, '\n'); q = z ? z + 1 : t; }
    for (char *z; (z = strchr(q, '\n')); q = z + 1) { *z = 0; l[nl % 5] = q; ++nl; }
    int o = snprintf(tail, tn, "\nChữ: %d dòng, cuối:", lines);
    for (int i = nl > 4 ? nl - 4 : 0; i < nl && o < (int)tn - 4; i++) {
        char *s1 = l[i % 5];
        size_t L = strlen(s1);
        if (L > 60) {                                      /* cat 60 byte, bo ky tu UTF-8 dang do */
            L = 60;
            while (L && ((unsigned char)s1[L] & 0xC0) == 0x80) --L;
            s1[L] = 0;
        }
        o += snprintf(tail + o, tn - o, "\n %s", s1);
    }
}

#define IMG_SIZE 0x10000
static uint32_t s_img_off;
static int s_img_n;

static void img_save(uint8_t c1, uint8_t c2, const uint8_t *d, size_t n)
{
    if (!s_log_part || !d || n > 4000 || s_img_n >= 12) return;      /* toi da 12 anh moi lan bat */
    if (s_img_off + 5 + n > IMG_SIZE) return;
    uint8_t h[5] = {'J', c1, c2, (uint8_t)(n >> 8), (uint8_t)n};
    uint32_t o = LOG_SIZE + TXT_SIZE + s_img_off;
    if (esp_partition_write(s_log_part, o, h, 5) == ESP_OK && esp_partition_write(s_log_part, o + 5, d, n) == ESP_OK) {
        s_img_off += 5 + n;
        ++s_img_n;
    }
}

static void img_scan(void)
{
    uint32_t off = 0;
    uint8_t h[5];
    while (off + 5 <= IMG_SIZE) {
        if (esp_partition_read(s_log_part, LOG_SIZE + TXT_SIZE + off, h, 5) != ESP_OK) break;
        if (h[0] == 0xFF) break;
        if (h[0] != 'J') { esp_partition_erase_range(s_log_part, LOG_SIZE + TXT_SIZE, IMG_SIZE); off = 0; break; }
        off += 5 + (h[3] << 8 | h[4]);
    }
    s_img_off = off > IMG_SIZE ? IMG_SIZE : off;
}

static bool s_gps_view;
void ui_info_long_press(void)                 /* goi trong luong LVGL (da khoa UI) */
{
    if (!s_log_part || s_gps_view) return;   /* v15: dang o man GPS thi giu lau khong xoa log */
    esp_partition_erase_range(s_log_part, 0, LOG_SIZE + TXT_SIZE + IMG_SIZE);
    s_log_off = 0;
    s_txt_off = 0;
    s_txt_lines = 0;
    s_img_off = 0;
    log_rec(0x10, 0, 0, 0);
    ui_toast("Đã xoá log VML");
}

static void log_start(void)
{
    /* v9: khe KHONG dang chay (truoc chi dung ota_1: neu firmware nap vao ota_1 thi log tat ma khong bao) */
    const esp_partition_t *run = esp_ota_get_running_partition();
    s_log_part = esp_ota_get_next_update_partition(NULL);
    if (!s_log_part || s_log_part == run) {
        s_log_part = NULL;
        board_ui_lock();
        ui_info("LOG VML: không tìm được vùng ghi log.\nChạm để tắt", 10000);
        board_ui_unlock();
        return;
    }
    uint8_t r[8];
    uint32_t off = 0, boots = 0, n25 = 0, n29 = 0, nc = 0, nd = 0, ng = 0, nbad = 0;
    int mn[3] = {256, 256, 256}, mx[3] = {-1, -1, -1};
    uint8_t last25[12][3], lim[10];
    int k25 = 0, kl = 0, lastlim = -1;
    bool seen[256] = {0};
    int distinct = 0;
    uint32_t head = ring_head(0, LOG_SIZE, 8), o0 = ring_oldest(0, LOG_SIZE, head);
    uint32_t nrec = ((head + LOG_SIZE - o0) % LOG_SIZE) / 8;
    for (uint32_t ri = 0; ri < nrec; ri++, off += 8) {
        if (esp_partition_read(s_log_part, (o0 + ri * 8) % LOG_SIZE, r, 8) != ESP_OK) break;
        if (r[0] == 0xFF) continue;
        switch (r[0]) {
        case 1:
            ++n25;
            for (int i = 0; i < 3; i++) { if (r[4 + i] < mn[i]) mn[i] = r[4 + i]; if (r[4 + i] > mx[i]) mx[i] = r[4 + i]; }
            if (!seen[r[6]]) { seen[r[6]] = true; ++distinct; }
            memcpy(last25[k25 % 12], r + 4, 3); ++k25;
            break;
        case 2:
            ++n29;
            if (r[6] != lastlim && kl < 10) { lim[kl++] = r[6]; lastlim = r[6]; }
            break;
        case 3: ++nc; break;
        case 4: ++nd; break;
        case 5: ++ng; break;
        case 6: case 7: case 8: break;               /* v14: Bluetooth / toc do / so goi moi phut */
        case 0x10: ++boots; break;
        default: ++nbad; break;
        }
        if (nbad) break;
    }
    s_log_off = head;
    char tail[330];
    img_scan();
    if (!nbad) txt_scan(tail, sizeof tail);
    else tail[0] = 0;
    if (nbad) {                                        /* khe ota_1 con firmware cu / rac: xoa, bat dau log moi */
        ESP_LOGW(TAG, "log: vung ota_1 khong phai log (%u ban ghi la) -> xoa", (unsigned)nbad);
        esp_partition_erase_range(s_log_part, 0, LOG_SIZE + TXT_SIZE + IMG_SIZE);
        s_log_off = 0;
        s_txt_off = 0;
        s_img_off = 0;
        log_rec(0x10, 0, 0, 0);
        board_ui_lock();
        ui_info("LOG VML: lần đầu, đã chuẩn bị vùng ghi log.\nAnh chạy xe có VML, lần bật sau sẽ hiện bảng.\nChạm để tắt", 10000);
        board_ui_unlock();
        return;
    }
    if (off && (n25 || n29 || ng || s_txt_lines)) {
        char *t = malloc(1500);
        if (t) {
            int o = snprintf(t, 1100, "LOG VML (%u bản ghi, %u lần bật). Chạm để tắt\n", (unsigned)(off / 8), (unsigned)boots);
            if (n25) {
                o += snprintf(t + o, 1100 - o, "Gói ngắn: %u lần đổi, %d giá trị cuối khác nhau\n b1 %02X..%02X  b2 %02X..%02X  b3 %d..%d\n Cuối:",
                              (unsigned)n25, distinct, mn[0], mx[0], mn[1], mx[1], mn[2], mx[2]);
                int s0 = k25 > 12 ? k25 - 12 : 0;
                for (int i = s0; i < k25 && o < 1000; i++) o += snprintf(t + o, 1100 - o, " %d", last25[i % 12][2]);
                o += snprintf(t + o, 1100 - o, "\n");
            }
            o += snprintf(t + o, 1100 - o, "Gói biển 29B: %u lần, biển:", (unsigned)n29);
            for (int i = 0; i < kl && o < 1040; i++) o += snprintf(t + o, 1100 - o, " %d", lim[i]);
            o += snprintf(t + o, 1100 - o, "\nChỉ dẫn: %u  Nối: %u  Ngắt: %u%s", (unsigned)ng, (unsigned)nc, (unsigned)nd,
                     "\nLog xoay vòng (giữ ~2-3 chuyến gần nhất)");
            snprintf(t + o, 1500 - o, "%s", tail);
            ESP_LOGI(TAG, "%s", t);
            board_ui_lock();
            ui_info(t, 30000);
            board_ui_unlock();
            free(t);
        }
    } else {
        char t[200];
        snprintf(t, sizeof t, "LOG VML: chưa có dữ liệu (%u lần bật, nối %u, ngắt %u).\nVML chưa gửi biển/chỉ dẫn nào.\nChạm để tắt",
                 (unsigned)boots, (unsigned)nc, (unsigned)nd);
        board_ui_lock();
        ui_info(t, 10000);
        board_ui_unlock();
    }
    /* v11: KHONG tu xoa (28/11 tu xoa lam mat log chay xe). Day thi dung ghi; giu lau tren bang log de xoa. */
    log_rec(0x10, (uint8_t)(boots >> 8), (uint8_t)boots, 0);
}

/* ---------- ghep khung ---------- */
static const uint8_t MAGIC[4] = {0xA5, 0x5A, 0x37, 0xC3};
static uint8_t *s_pkt;
static size_t s_used, s_expect;

static void on_frame(const uint8_t *p, size_t n)
{
    if (n > 13 && ((p[12] == 0x01 && p[13] == 0x01) || (p[12] == 0x40 && p[13] == 0xFE))) {   /* goi du lieu (khong tinh nhip 02FF) */
        board_ui_lock();
        arb_data(UI_SRC_VML);
        board_ui_unlock();
    }
    if (n == 22 && p[12] == 0x0E && p[13] == 0x00) {
        if (s_handle) esp_spp_write(s_handle, sizeof H1V_INFO - 1, (uint8_t *)H1V_INFO);
        ESP_LOGI(TAG, "app hoi thong tin -> tra loi H1V");
    } else if (n >= 23 && n <= 64 && p[12] == 0x01 && p[13] == 0x01) {   /* bien hien tai: byte cuoi truoc 8 byte duoi (29 byte -> byte 20) */
        ++s_n0101;
        {
            static uint8_t l25[3], l29[3];
            static bool h25, h29;
            (void)l25; (void)h25;                      /* 28/11: goi ngan 86 A0 xx khong phai toc do (chay xe van 0): bo */
            if (n == 29) {
                uint8_t v[3] = {p[14], p[15], p[20]};
                if (!h29 || memcmp(l29, v, 3)) {
                    memcpy(l29, v, 3); h29 = true; log_rec(2, v[0], v[1], v[2]);
                }
                int32_t cm = p[14] << 8 | p[15];       /* v12: met dem nguoc (0x86A0 = khong co) -> toc do */
                board_ui_lock();
                if (cm == 0x86A0) cd_reset(0);
                else cd_feed(0, cm, now_ms());
                board_ui_unlock();
            }
        }
        {                                              /* 27/11: con co loai 25 byte (trong nha) -> ban thu: hien hex de xac minh */
            static uint8_t last[64];
            static size_t last_n;
            if (0 && n != 29 && n != 25 && (n != last_n || memcmp(last, p, n))) {
                memcpy(last, p, n);
                last_n = n;
                char t[96];
                int o = snprintf(t, sizeof t, "0101 (%u):", (unsigned)n);
                for (size_t i = 14; i < n - 8 && o < (int)sizeof t - 4; i++) o += snprintf(t + o, sizeof t - o, " %02X", p[i]);
                board_ui_lock();
                ui_toast(t);
                board_ui_unlock();
            }
        }
        s_cur_at = now_ms();
        if (!s_cur) {
            s_cur = true;
            board_ui_lock();
            push_live();
            board_ui_unlock();
        }
        if (n == 29 && p[20] != s_last_lim) {           /* 27/11: loai 25 byte (86 A0 xx) chua ro nghia (toc do?) -> chi hien hex, khong dung lam bien */
            s_last_lim = p[20];
            int last = s_last_lim;
            ESP_LOGI(TAG, "VML LIMIT CANDIDATE: %d", last);
#if VML_SHOW_LIMIT
            board_ui_lock();
            if (last >= 5 && last <= 150 && last % 5 == 0) {
                s_last_lim_shown = last;
                ui_set_speed_limit(last);              /* bien hien tai */
            } else {                                   /* 27/11: VML gui 0 (mat GPS trong nha?): giu bien cu, bao de biet */
                char t[48];
                snprintf(t, sizeof t, "VML gửi biển %d, giữ biển cũ", last);
                ui_toast(t);
            }
            board_ui_unlock();
#endif
        }
    } else if (n >= 14 && p[12] == 0x40 && p[13] == 0xFE) {
        ++s_n40fe;
        on_guidance(p, n);
    } else if (n > 13 && p[12] == 0x03 && p[13] == 0x00) {
        static int k0300;                              /* 28/11: anh JPEG ~1,2 KB moi giay (chua ro: lan / nga re / camera?) */
        if (k0300++ % 300 == 0) { img_save(0x03, 0x00, p, n); log_txt("ANH 0300 %u byte (lan %d)", (unsigned)n, k0300); }
    } else if (n > 13 && p[12] == 0x02 && p[13] == 0xFF) {
        ++s_n02ff;                                     /* 28/11: heartbeat ~4 s (payload FF + so thu tu): chi dem, khong ghi log */
    } else {
        hexlog("goi la", p, n > 256 ? 256 : n);
        static int last_cmd = -1;                      /* ban thu: bao goi la (co the la lenh xoa chi dan) */
        int cmd = n > 13 ? p[12] << 8 | p[13] : -2;
        {
            char hx[3 * 40 + 1];
            int o = 0;
            for (size_t i = 0; i < n && i < 40; i++) o += snprintf(hx + o, sizeof hx - o, "%02X", p[i]);
            log_txt("LA %04X %u %s", cmd & 0xFFFF, (unsigned)n, hx);
        }
        if (cmd != last_cmd) {
            last_cmd = cmd;
            char t[48];
            snprintf(t, sizeof t, "VML gói lạ %04X, %u byte", cmd & 0xFFFF, (unsigned)n);
            board_ui_lock();
            ui_toast(t);
            board_ui_unlock();
        }
    }
}

static void feed(uint8_t v)
{
    if (s_used < 4 && v != MAGIC[s_used]) {
        s_used = v == MAGIC[0] ? 1 : 0;
        if (s_used) s_pkt[0] = v;
        return;
    }
    s_pkt[s_used++] = v;
    if (s_used == 8) {
        uint32_t len = be32(s_pkt + 4);
        if (len < 6 || len > PKT_MAX - 8) {
            s_used = s_expect = 0;
            return;
        }
        s_expect = len + 8;
    }
    if (!s_expect || s_used != s_expect) return;
    on_frame(s_pkt, s_used);
    s_used = s_expect = 0;
}

/* ---------- v14: canh ket noi ----------
 * 29/11: dien thoai vao Android Auto -> VML mat ket noi, noi lai rat kho (phai rut dien HUD nhieu lan). */
#define IDLE_KICK_MS 60000                  /* dang noi ma 60 s khong nhan byte nao (binh thuong co nhip 02FF ~4 s) -> HUD tu ngat */
static RTC_NOINIT_ATTR uint32_t s_autorst; /* so lan tu khoi dong lai lien tiep ma chua noi duoc (toi da 2) */
static volatile bool s_restart_req;
static const char *const BT_NAME[] = {"", "ghep doi OK", "ghep doi LOI ma", "ACL noi, stat", "ACL ngat, ly do", "SPP mo", "",
                                      "SPP dong, status", "HUD tu ngat (VML im 60 s)", "khoi dong lai (giu o VML)",
                                      "tu khoi dong lai (dien thoai cham 3 lan khong mo SPP)",
                                      "tu khoi dong lai (ghep doi loi 2 lan)",
                                      "tu khoi dong lai (dien thoai noi ACL 20 s khong mo SPP)"};

void ui_src_long_press(void)                 /* luong LVGL: chi dat co, vml_task lam */
{
    s_restart_req = true;
    ui_toast("Khởi động lại Bluetooth HUD...");
}

static void hud_restart(uint8_t why)
{
    bt_ev(why, 0, 0);
    while (s_btq_r != s_btq_w) {
        uint32_t e = s_btq[s_btq_r % 16];
        s_btq_r++;
        log_rec(6, e & 0xFF, e >> 8 & 0xFF, e >> 16 & 0xFF);
    }
    crash_note(why == 11 ? "ghep doi loi 2 lan" : why == 12 ? "ACL 20 s khong mo SPP" : why == 9 ? "cham ACL 3 lan khong mo SPP"
               : why == 10 ? "giu o nguon / Bluetooth ket" : "Bluetooth");
    vTaskDelay(pdMS_TO_TICKS(1200));
    esp_restart();
}

/* ---------- v15: man kiem tra GPS (giu 3 s o toc do) + gio tu GPS ---------- */
static volatile bool s_gps_req;
void ui_speed_long_press(void) { s_gps_req = true; }   /* luong LVGL */

static void gps_text(char *b, size_t n)
{
    gps_info_t g;
    gps_get(&g);
    int o = snprintf(b, n, "KIỂM TRA GPS (chạm để tắt)\n");
    o += snprintf(b + o, n - o, "RAM trống %u KB (thấp nhất %u) · BLE %d\n",           /* 30/11 ban gop: theo doi RAM */
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                  (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024), ble_bd_state());
    if (!g.bytes) {
        snprintf(b + o, n - o, "Chưa nhận byte nào từ module.\nKiểm tra dây: TX module -> IO35 (giắc P3),\nVCC -> 3.3V, GND -> GND.");
        return;
    }
    o += snprintf(b + o, n - o, "Dữ liệu: %u byte/s, %u câu NMEA%s\n", (unsigned)g.bps, (unsigned)g.sentences,
                  g.bps && !g.sentences ? " (sai tốc độ baud?)" : "");
    o += snprintf(b + o, n - o, "Vệ tinh: %d   HDOP: %.1f\n", g.sats, g.hdop);
    if (!g.fix) {
        snprintf(b + o, n - o, "CHƯA BẮT ĐƯỢC VỊ TRÍ (chưa Fix)\nĐể chỗ thoáng, lần đầu 30 s - vài phút.\nĐèn module chớp mỗi giây = đã Fix.");
        return;
    }
    int h = (g.hh + 7) % 24;
    snprintf(b + o, n - o, "ĐÃ FIX\nTốc độ: %.0f km/h   Hướng: %.0f°\n%.5f, %.5f\nGiờ GPS: %02d:%02d:%02d  %02d/%02d/%04d",
             g.kmh, g.course, g.lat, g.lon, h, g.mm, g.ss, g.day, g.mon, g.year);
}

static void gps_tick(int64_t t)
{
    static int64_t at;
    if (s_gps_req) {
        s_gps_req = false;
        s_gps_view = true;
        char b[400];
        gps_text(b, sizeof b);
        board_ui_lock();
        ui_info(b, 600000);
        board_ui_unlock();
        at = t;
    }
    if (t - at < 1000) return;
    at = t;
    if (s_gps_view) {
        char b[400];
        gps_text(b, sizeof b);
        board_ui_lock();
        s_gps_view = ui_info_set(b);
        board_ui_unlock();
    }
    gps_info_t g;                                /* gio tu GPS (VML khong gui gio), moi 30 s */
    static int64_t clk_at;
    gps_get(&g);
    {                                            /* 30/11: o GPS tren thanh tren (ui_set_gps_mod tu bo qua khi khong doi) */
        static int miss;
        miss = g.bps ? 0 : miss + 1;
        int st = miss >= 3 ? 0 : g.fix ? 2 : 1;   /* 3 s khong co byte nao = khong co module / rut day */
        board_ui_lock();
        ui_set_gps_mod(st, g.sats);
        board_ui_unlock();
    }
    if (g.year >= 2024 && g.mon >= 1 && t - g.at_ms < 3000 && t - clk_at > 30000) {
        clk_at = t;
        int h = g.hh + 7, d = g.day, m = g.mon, y = g.year;
        static const int md[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if (h >= 24) {
            h -= 24;
            int dm = md[m - 1] + (m == 2 && y % 4 == 0);
            if (++d > dm) { d = 1; if (++m > 12) { m = 1; ++y; } }
        }
        int yy = m < 3 ? y - 1 : y;              /* thu trong tuan (Sakamoto), 0 = Chu nhat */
        static const int tk[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
        int wd = (yy + yy / 4 - yy / 100 + yy / 400 + tk[m - 1] + d) % 7;
        board_ui_lock();
        ui_set_time(h, g.mm, wd);
        ui_set_date(d, m);
        ui_set_clock_synced(true);
        board_ui_unlock();
    }
}

static void bt_watch(void)
{
    int64_t t = now_ms();
    gps_tick(t);
    while (s_btq_r != s_btq_w) {                 /* su kien BT -> log */
        uint32_t e = s_btq[s_btq_r % 16];
        s_btq_r++;
        uint8_t c = e & 0xFF, d1 = e >> 8 & 0xFF;
        log_rec(6, c, d1, e >> 16 & 0xFF);
        if (c < sizeof BT_NAME / sizeof BT_NAME[0]) {
            if (c == 2 || c == 3 || c == 4 || c == 7) log_txt("BT %s %u", BT_NAME[c], d1);
            else log_txt("BT %s", BT_NAME[c]);
        }
    }
    static bool kicked;
    if (!s_handle) kicked = false;
    if (s_handle && !kicked && t - s_last_rx > IDLE_KICK_MS) {
        kicked = true;
        bt_ev(8, 0, 0);
        esp_spp_disconnect(s_handle);
        board_ui_lock();
        ui_toast("VML im 60 giây: HUD ngắt để app nối lại");
        board_ui_unlock();
    }
    static int64_t scan_at;
    if (!s_handle && t - scan_at > 10000) {      /* chua noi: 10 s bat lai cho tim thay/cho noi mot lan */
        scan_at = t;
        esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
    }
    if (s_auth_reset) {
        s_auth_reset = false;
        if (s_autorst > 100) s_autorst = 0;
        if (!s_handle && s_autorst < 2) {
            ++s_autorst;
            board_ui_lock();
            ui_toast("Ghép đôi lỗi: HUD tự khởi động lại");
            board_ui_unlock();
            vTaskDelay(pdMS_TO_TICKS(1500));
            hud_restart(11);
        }
    }
    /* v15 (log 30/11): xoa thiet bi tren dien thoai roi ghep lai -> dien thoai noi ACL nhung KHONG ghep doi, KHONG mo SPP
     * (khong co su kien ghep doi nao), ngoi im 24 s roi ngat, thu lai... cho toi khi rut dien HUD. Rut dien thi vao ngay.
     * -> ACL noi 20 s ma chua mo SPP: tu khoi dong lai (toi da 2 lan lien tiep chua noi duoc). */
    if (!s_handle && s_acl_wait && t - s_acl_wait > 20000) {
        s_acl_wait = 0;
        if (s_autorst > 100) s_autorst = 0;
        if (s_autorst < 2) {
            ++s_autorst;
            board_ui_lock();
            ui_toast("Bluetooth HUD kẹt: tự khởi động lại");
            board_ui_unlock();
            hud_restart(12);
        }
    }
    if (s_restart_req) {
        s_restart_req = false;
        hud_restart(9);
    }
    if (!s_handle && s_acl_try >= 3 && !s_auth_fail_n && t - s_acl_first < 180000) {
        if (s_autorst > 100) s_autorst = 0;      /* RTC chua khoi tao (cap dien lan dau) */
        s_acl_try = 0;
        if (s_autorst < 2) {
            ++s_autorst;
            board_ui_lock();
            ui_toast("Bluetooth HUD kẹt: tự khởi động lại");
            board_ui_unlock();
            hud_restart(10);
        }
    }
    static int64_t min_at;
    static int a0, b0, c0;
    if (t - min_at >= 60000) {                   /* so goi moi phut (loai 8): biet VML im han hay chi treo dan duong */
        min_at = t;
        int a = s_n0101 - a0, b = s_n40fe - b0, c = s_n02ff - c0;
        a0 = s_n0101; b0 = s_n40fe; c0 = s_n02ff;
        if (s_handle || a || b || c) log_rec(8, a > 255 ? 255 : a, b > 255 ? 255 : b, c > 255 ? 255 : c);
    }
}

/* VML vua duoc giu HUD (src_arb): ve lai tu trang thai dang theo doi. Trong khoa UI. */
static void vml_repaint(void)
{
    if (!vml_own()) return;
    ui_set_phone(s_handle != 0);
    if (s_data || s_turn || s_sign || s_warn || s_cur) {
        ui_set_signal(true);
        ui_set_waze(true);
    }
    if (s_last_lim_shown > 0) ui_set_speed_limit(s_last_lim_shown);
    if (s_lim) ui_set_limit_icon(&s_lim_dsc);
    if (s_turn) {
        ui_set_nav_icon(s_nav_icon);
        ui_set_nav(true, s_turn_code, (int)s_turn_disp, 0, s_street, 0);
    }
    push_alerts();
    push_live();
}
static void vml_gain(void) { s_repaint = true; hlp_dash_lane_speed_only(true); }
static void vml_lose(void) { hlp_dash_lane_speed_only(false); }
void ui_src_click(void) { arb_next(); }       /* luong LVGL (da khoa UI): cham o nguon = doi app */

static void vml_task(void *arg)
{
    uint8_t buf[256];
    for (;;) {
        size_t n = xStreamBufferReceive(s_rx, buf, sizeof buf, pdMS_TO_TICKS(250));
        if (n) {
            if (s_used && now_ms() - s_last_rx > 1000) s_used = s_expect = 0;   /* khung cu bi dut: bo, bat dau lai (nhu ban test V5) */
            s_last_rx = now_ms();
        }
        if (s_open_evt) {
            s_open_evt = false;
            log_rec(3, 0, 0, 0);
            s_used = s_expect = 0;
            s_lost_at = 0;
            s_last_rx = now_ms();                  /* v14: moc cho bo canh "VML im" */
            s_autorst = 0;
            s_last_lim = -1;                       /* noi lai: neu VML gui lai bien hien tai thi ve lai (khong xoa bien cu) */
            board_ui_lock();
            arb_conn(UI_SRC_VML, true);
            ui_set_phone(true);
            if (++s_conn_n > 1) {                  /* ban thu: bao so goi da nhan de biet VML noi lai co gui lai khong */
                char t[96];
                snprintf(t, sizeof t, "Nối lại %d, biển %d, gói %d/%d%s", s_conn_n - 1,
                         s_last_lim_shown, s_n0101, s_n40fe, s_drop ? ", mất" : "");
                ui_toast(t);
            }
            {
                static bool told;                  /* lan noi dau sau khi HUD vua sap: bao lai ly do (luc khoi dong de bi lo) */
                esp_reset_reason_t rr = esp_reset_reason();
                if (!told && (rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT || rr == ESP_RST_BROWNOUT)) {
                    told = true;
                    ui_toast(rr == ESP_RST_BROWNOUT ? "HUD vừa khởi động lại do sụt nguồn" : "HUD vừa khởi động lại do lỗi");
                }
            }
            s_data = true;                         /* VML noi la len man chay ngay, khong doi goi dau tien */
            ui_set_signal(true);
            ui_set_waze(true);
            ui_set_speed(-1);
            ui_set_keep_on(true);
            board_ui_unlock();
        }
        if (s_close_evt) {                         /* chua xoa: VML thuong noi lai ngay, chi dan cu van dung */
            s_close_evt = false;
            log_rec(4, 0, 0, 0);
            s_lost_at = now_ms();
            board_ui_lock();
            ui_set_phone(false);
            if (arb_up(UI_SRC_WAZE) || arb_up(UI_SRC_GOFA)) arb_conn(UI_SRC_VML, false);   /* app khac dang noi: chuyen ngay */
            board_ui_unlock();
        }
        if (s_lost_at && s_turn && now_ms() - s_lost_at > TURN_LOST_MS) {
            board_ui_lock();
            s_turn = false;
            ui_set_nav(false, 0, -1, 0, s_street, 0);
            ui_set_nav_icon(NULL);
            push_alerts();
            push_live();
            board_ui_unlock();
        }
        if (s_lost_at && now_ms() - s_lost_at > GRACE_MS) {
            s_lost_at = 0;
            reset_all();
            board_ui_lock();
            arb_conn(UI_SRC_VML, false);
            board_ui_unlock();
        }
        if (s_repaint) {
            s_repaint = false;
            board_ui_lock();
            vml_repaint();
            board_ui_unlock();
        }
        bt_watch();
        {                                          /* 30/11: dong trang thai ra the nho moi 5 s; chay on dinh 90 s thi xoa dem sap */
            static int64_t st_at = 5000;
            static bool ok_done;
            int64_t tn = now_ms();
            if (!ok_done && tn > 90000) { ok_done = true; crash_ok(); }
            if (tn > st_at && sdlog_state() > 0) {
                st_at = tn + 5000;
                gps_info_t g;
                gps_get(&g);
                int ow = arb_owner();
                sdlog_line("TT giu=%s vml=%d ble=%d gps=%s/%dvt/%dkmh/%uB RAM=%uK min=%uK mat=%u",
                           ow == UI_SRC_VML ? "VML" : ow == UI_SRC_WAZE ? "Waze" : ow == UI_SRC_GOFA ? "GOFA" : "-",
                           s_state, ble_bd_state(), g.fix ? "fix" : "no", g.sats, (int)(g.kmh + 0.5f), (unsigned)g.bps,
                           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                           (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024), sdlog_lost());
            }
        }
        {                                          /* 30/11 ban gop: ghi RAM con trong vao log (1 phut sau khi bat, roi moi 10 phut) */
            static int64_t ram_at = 60000;
            if (now_ms() > ram_at) {
                ram_at = now_ms() + 600000;
                log_txt("RAM %u KB, thap nhat %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                        (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024));
            }
        }
        if (s_auth_fail) {
            s_auth_fail = false;
            board_ui_lock();
            ui_toast("Ghép đôi lỗi: vào Bluetooth điện thoại, Bỏ ghép đôi HUD rồi ghép lại");
            board_ui_unlock();
        }
        for (size_t i = 0; i < n; i++) feed(buf[i]);
        tick_speed();
        expire();
    }
}

/* ---------- Bluetooth ---------- */
static void gap_cb(esp_bt_gap_cb_event_t ev, esp_bt_gap_cb_param_t *p)
{
    switch (ev) {
    case ESP_BT_GAP_CFM_REQ_EVT:
        esp_bt_gap_ssp_confirm_reply(p->cfm_req.bda, true);
        break;
    case ESP_BT_GAP_PIN_REQ_EVT: {
        esp_bt_pin_code_t pin = {'1', '2', '3', '4'};
        esp_bt_gap_pin_reply(p->pin_req.bda, true, 4, pin);
        break;
    }
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        if (p->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "ghep doi xong: %s", (const char *)p->auth_cmpl.device_name);
            s_auth_fail_n = 0;
            bt_ev(1, 0, 0);
        } else {
            /* v14: KHONG xoa khoa ben HUD nua. Truoc day loi thoang qua (dien thoai ban Android Auto, het gio) cung xoa khoa
             * -> dien thoai van giu khoa cu -> lan nao cung loi -> noi/ngat lien tuc cho toi khi bo ghep doi tren dien thoai.
             * Xoa khoa HUD khong giup gi: dien thoai bo ghep doi thi tu ghep lai (Just Works) va ghi de khoa. */
            ESP_LOGW(TAG, "ghep doi loi (ma %d)", p->auth_cmpl.stat);
            bt_ev(2, (uint8_t)p->auth_cmpl.stat, 0);
            if (++s_auth_fail_n >= 2) {
                /* 30/11: anh xoa thiet bi tren dien thoai roi ghep lai -> phai rut dien HUD moi duoc.
                 * Loi 2 lan lien tiep: khoi dong lai (khong xoa khoa: dien thoai con khoa thi xoa lam hong them). */
                s_auth_fail = true;
                s_auth_reset = true;
            }
        }
        break;
    case ESP_BT_GAP_ACL_CONN_CMPL_STAT_EVT:            /* v14: dien thoai cham toi HUD (truoc khi mo SPP) */
        bt_ev(3, (uint8_t)p->acl_conn_cmpl_stat.stat, 0);
        if (p->acl_conn_cmpl_stat.stat == ESP_BT_STATUS_SUCCESS && !s_handle) {
            int64_t t = esp_timer_get_time() / 1000;
            if (!s_acl_try || t - s_acl_first > 180000) { s_acl_try = 0; s_acl_first = t; }
            ++s_acl_try;
            s_acl_wait = t;
        }
        break;
    case ESP_BT_GAP_ACL_DISCONN_CMPL_STAT_EVT:
        bt_ev(4, (uint8_t)p->acl_disconn_cmpl_stat.reason, 0);
        s_acl_wait = 0;
        if (!s_handle) esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
        break;
    default:
        break;
    }
}

static void spp_cb(esp_spp_cb_event_t ev, esp_spp_cb_param_t *p)
{
    switch (ev) {
    case ESP_SPP_INIT_EVT:
        esp_bt_gap_set_device_name(CONFIG_EVCARHUD_VML_NAME);
        esp_spp_start_srv(ESP_SPP_SEC_NONE, ESP_SPP_ROLE_SLAVE, 0, "SPP_SERVER");
        break;
    case ESP_SPP_START_EVT:
        esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
        s_state = 1;
        ESP_LOGI(TAG, "dang cho VietMap Live (ten \"%s\")", CONFIG_EVCARHUD_VML_NAME);
        break;
    case ESP_SPP_SRV_OPEN_EVT:
        s_handle = p->srv_open.handle;
        s_acl_try = 0;
        s_acl_wait = 0;
        bt_ev(5, 0, 0);
        s_state = 2;
        s_open_evt = true;
        xStreamBufferReset(s_rx);
        ESP_LOGI(TAG, "VietMap Live da noi");
        break;
    case ESP_SPP_CLOSE_EVT:
        s_handle = 0;
        s_state = 1;
        s_close_evt = true;
        bt_ev(7, (uint8_t)p->close.status, 0);
        /* v14: ngat xong bat lai cho tim thay + cho noi (1 ket noi ACL: co luc controller khong tu quet lai) */
        esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
        ESP_LOGI(TAG, "VietMap Live ngat (status %d)", p->close.status);
        break;
    case ESP_SPP_DATA_IND_EVT:
        if (xStreamBufferSend(s_rx, p->data_ind.data, p->data_ind.len, pdMS_TO_TICKS(30)) != p->data_ind.len) {
            ++s_drop;
            ESP_LOGW(TAG, "day bo dem, mat %u byte", p->data_ind.len);
        }
        break;
    default:
        break;
    }
}

int vml_link_state(void) { return s_state; }

#if CONFIG_EVCARHUD_SDLOG
static void sd_boot(void *arg)                    /* 30/11: gan the nho tre 20 s: neu the gay treo thi HUD da chay duoc truoc */
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(20000));
    crash_stage(30);
    bool ok = sdlog_start();
    crash_stage(ok ? 31 : 32);
    board_ui_lock();
    ui_toast(ok ? "Thẻ nhớ: đang ghi log" : "Không đọc được thẻ nhớ");
    board_ui_unlock();
    vTaskDelete(NULL);
}
#endif

void vml_link_start(void)
{
    s_pkt = heap_caps_malloc(PKT_MAX, MALLOC_CAP_8BIT);
    s_jd_pool = heap_caps_malloc(JD_POOL, MALLOC_CAP_8BIT);
    s_work = heap_caps_malloc(IMG * IMG * 2, MALLOC_CAP_8BIT);
    s_nav_px = heap_caps_malloc(IMG * IMG, MALLOC_CAP_8BIT);
    s_sign_px = heap_caps_calloc(1, IMG * IMG * 3, MALLOC_CAP_8BIT);
    s_warn_px = heap_caps_calloc(1, IMG * IMG * 3, MALLOC_CAP_8BIT);   /* v12: anh re mau (RGB565A8) */
    s_lim_px = heap_caps_calloc(1, IMG * IMG * 3, MALLOC_CAP_8BIT);
#if CONFIG_BT_BLE_ENABLED
    s_rx = xStreamBufferCreate(8 * 1024, 1);       /* 30/11 ban gop: 16 -> 8 KB nhuong RAM cho BLE */
#else
    s_rx = xStreamBufferCreate(16 * 1024, 1);
#endif
    if (!s_pkt || !s_work || !s_nav_px || !s_sign_px || !s_warn_px || !s_rx) {
        ESP_LOGE(TAG, "thieu RAM");
        s_state = -1;
        return;
    }
    dsc_init(&s_nav_dsc, s_nav_px, LV_COLOR_FORMAT_A8, 1);
    round_mask(s_sign_px);
    dsc_init(&s_sign_dsc, s_sign_px, LV_COLOR_FORMAT_RGB565A8, 3);
    dsc_init(&s_warn_dsc, s_warn_px, LV_COLOR_FORMAT_RGB565A8, 3);
    if (s_lim_px) {
        round_mask(s_lim_px);
        dsc_init(&s_lim_dsc, s_lim_px, LV_COLOR_FORMAT_RGB565A8, 3);
    }

    int bad = crash_bad_boots();                  /* 30/11: sap lien tiep -> che do an toan (tat bot phan moi) */
    crash_stage(10);
#if CONFIG_EVCARHUD_SDLOG
    if (bad < 3) xTaskCreate(sd_boot, "sd_boot", 4096, NULL, 2, NULL);   /* the nho: gan sau 20 s (tach loi treo) */
#endif
    {
        const esp_app_desc_t *ad = esp_app_get_description();
        sdlog_line("==== EVCarHUD 2.8 gop %s, khoi dong (ly do %d), sap lien tiep %d, RAM %u KB ====", ad ? ad->version : "?",
                   (int)esp_reset_reason(), bad, (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
        char cr[300];
        if (crash_text(cr, sizeof cr)) sdlog_line("%s", cr);
    }
    crash_stage(11);
#if CONFIG_BT_BLE_ENABLED
    esp_bt_controller_config_t cc = BT_CONTROLLER_INIT_CONFIG_DEFAULT();   /* 30/11 ban gop: Classic + BLE (BTDM) */
    esp_err_t e = esp_bt_controller_init(&cc);
    if (e == ESP_OK) e = esp_bt_controller_enable(ESP_BT_MODE_BTDM);
#else
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_BLE));      /* ban VML rieng: chi Bluetooth thuong */
    esp_bt_controller_config_t cc = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    esp_err_t e = esp_bt_controller_init(&cc);
    if (e == ESP_OK) e = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
#endif
    esp_bluedroid_config_t bc = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    bc.ssp_en = true;
    if (e == ESP_OK) e = esp_bluedroid_init_with_cfg(&bc);
    if (e == ESP_OK) e = esp_bluedroid_enable();
    if (e == ESP_OK) e = esp_bt_gap_register_callback(gap_cb);
    if (e == ESP_OK) e = esp_spp_register_callback(spp_cb);
    esp_spp_cfg_t sc = {.mode = ESP_SPP_MODE_CB, .enable_l2cap_ertm = true, .tx_buffer_size = 0};
    if (e == ESP_OK) e = esp_spp_enhanced_init(&sc);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "khoi dong Bluetooth loi: %s", esp_err_to_name(e));
        s_state = -1;
        return;
    }
    crash_stage(12);
    esp_bt_io_cap_t io = ESP_BT_IO_CAP_NONE;
    esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &io, sizeof io);
    board_ui_lock();
    arb_hooks(UI_SRC_VML, vml_gain, vml_lose);
    board_ui_unlock();
    log_start();
    {
        char cr[300];
        if (crash_text(cr, sizeof cr)) log_txt("%s", cr);
    }
    crash_stage(13);
    if (bad < 2) ble_bd_start();                  /* 30/11: Waze Mod / GOFA / LANE / xADAS qua BLE cung luc */
    crash_stage(14);
    if (bad < 3) gps_start();                     /* v15: module GPS rieng IO35 (khong co module thi chi dem 0 byte) */
    if (bad >= 2) {
        log_txt("che do an toan: sap lien tiep %d, tat BLE%s", bad, bad >= 3 ? " + GPS + the nho" : "");
        board_ui_lock();
        ui_toast(bad >= 3 ? "Chế độ an toàn: tắt Waze/GOFA, GPS, thẻ nhớ (HUD sập lặp lại)"
                          : "Chế độ an toàn: tắt Waze/GOFA (HUD sập lặp lại)");
        board_ui_unlock();
    }
    log_txt("RAM sau khi bat Bluetooth: %u KB (lon nhat %u KB)", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
            (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
    crash_stage(15);
    xTaskCreate(vml_task, "vml", 8192, NULL, 4, NULL);
    ESP_LOGI(TAG, "SPP len, RAM trong con %u byte", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
