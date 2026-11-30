/* Ban 2.8 gop (30/11): BLE tren Bluedroid, chay CUNG LUC voi Bluetooth thuong (SPP) cua VietMap Live (vml_link.c).
 * NimBLE (ble_link.c, ban thuong) khong chay chung Classic duoc nen dich vu GATT duoc viet lai bang API Bluedroid,
 * cung UUID / cung du lieu voi ble_link.c:
 *   - HLP/1 Waze Mod     8a7e0001 (TX ghi, RX notify, CAPS doc)
 *   - xADAS HUD Link     39b30001 (khung 10 byte)
 *   - Cap nhat firmware  4556d0f0 (CTRL doc/ghi/notify, DATA ghi)
 *   - App LANE           4556d001 / 4556d005 (T1 den, A1 toc do, S1 bien, K1 gio)
 *   - GOFA               0x2A60 (0x3030.. ghi protobuf) + Device Information 0x180A
 * Quang ba xen ke moi 1 s (nhu P4 1.0.47): goi Waze Mod (ten CONFIG_EVCARHUD_BLE_NAME + UUID HLP) va goi GOFA
 * (UUID dinh danh co MAC dat DAU TIEN + ten HUD_xxxx). App nao gui du lieu truoc giu HUD (src_arb.c). */
#include "sdkconfig.h"
#include "ble_bd.h"

#if CONFIG_EVCARHUD_VML && CONFIG_BT_BLE_ENABLED

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_bt_device.h"
#include "esp_gap_ble_api.h"
#include "esp_gatt_common_api.h"
#include "esp_gatts_api.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "freertos/queue.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#include "board.h"
#include "dashboard.h"
#include "dashboard_hlp.h"
#include "gofa.h"
#include "link.h"
#include "ota.h"
#include "src_arb.h"
#include "xadas.h"

static const char *TAG = "ble";

/* ---------- UUID (thu tu byte nhu tren day: little endian, giong NimBLE) ---------- */
#define HLP_U(n) {0x01, 0x00, 0x4c, 0x50, 0x4c, 0x48, 0x9d, 0x9a, 0x48, 0x4c, 0x6e, 0x4d, (n), 0x00, 0x7e, 0x8a}
#define OTA_U(n) {0x10, 0x2f, 0x7b, 0x0e, 0x1c, 0x5a, 0x3f, 0x9d, 0x7e, 0x4b, 0x2a, 0x8c, (n), 0xd0, 0x56, 0x45}
#define XA_U(n) {0xfe, 0x7c, 0x06, 0x0f, 0xff, 0xc2, 0xfd, 0xa6, 0x1f, 0x46, 0xbb, 0x52, (n), 0x00, 0xb3, 0x39}
static const uint8_t U_HLP[16] = HLP_U(0x01), U_HLP_TX[16] = HLP_U(0x02), U_HLP_RX[16] = HLP_U(0x03), U_HLP_CAPS[16] = HLP_U(0x04);
static const uint8_t U_XA[16] = XA_U(0x01), U_XA_FR[16] = XA_U(0x02);
static const uint8_t U_OTA[16] = OTA_U(0xf0), U_OTA_CTRL[16] = OTA_U(0xf1), U_OTA_DATA[16] = OTA_U(0xf2);
static const uint8_t U_LANE[16] = OTA_U(0x01), U_LANE_W[16] = OTA_U(0x05);
static const uint16_t U_GOFA = 0x2A60, U_DIS = 0x180A;
static const uint16_t U_G[6] = {0x3030, 0x3031, 0x3032, 0x3033, 0x3038, 0x3039};
static const uint16_t U_D[4] = {0x2A26, 0x2A27, 0x2A24, 0x2A3F};
static const uint16_t U_PRI = ESP_GATT_UUID_PRI_SERVICE, U_CHAR = ESP_GATT_UUID_CHAR_DECLARE, U_CCC = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;
static const char CAPS[] = "{\"v\":1,\"caps\":{\"transport\":\"ble\",\"maxFrame\":512}}";

static const uint8_t P_W = ESP_GATT_CHAR_PROP_BIT_WRITE | ESP_GATT_CHAR_PROP_BIT_WRITE_NR;
static const uint8_t P_N = ESP_GATT_CHAR_PROP_BIT_NOTIFY;
static const uint8_t P_R = ESP_GATT_CHAR_PROP_BIT_READ;
static const uint8_t P_RWN = ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_WRITE | ESP_GATT_CHAR_PROP_BIT_NOTIFY;
static uint8_t s_ccc_hlp[2], s_ccc_ota[2];

#define PERM_RW (ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE)
#define VAL_MAX 512
/* bang thuoc tinh: khai bao dich vu / dac tinh tra loi tu dong; gia tri do app tra loi (ghi / doc dong) */
#define SVC16(u) {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&U_PRI, ESP_GATT_PERM_READ, 2, 2, (uint8_t *)&(u)}}
#define SVC128(u) {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&U_PRI, ESP_GATT_PERM_READ, 16, 16, (uint8_t *)(u)}}
#define DECL(p) {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&U_CHAR, ESP_GATT_PERM_READ, 1, 1, (uint8_t *)&(p)}}
/* 30/11: max_length 0 -> Bluedroid KHONG cap 512 byte RAM cho moi gia tri (17 gia tri = 8,7 KB); app tu tra loi nen khong can */
#define V128(u) {{ESP_GATT_RSP_BY_APP}, {ESP_UUID_LEN_128, (uint8_t *)(u), PERM_RW, 0, 0, NULL}}
#define V16(u) {{ESP_GATT_RSP_BY_APP}, {ESP_UUID_LEN_16, (uint8_t *)&(u), PERM_RW, 0, 0, NULL}}
#define CCC(b) {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&U_CCC, PERM_RW, 2, 2, (b)}}

enum { H_SVC, H_TX_D, H_TX, H_RX_D, H_RX, H_RX_CCC, H_CAPS_D, H_CAPS, H_N };
static const esp_gatts_attr_db_t DB_HLP[H_N] = {
    SVC128(U_HLP), DECL(P_W), V128(U_HLP_TX), DECL(P_N), V128(U_HLP_RX), CCC(s_ccc_hlp), DECL(P_R), V128(U_HLP_CAPS)};
enum { X_SVC, X_FR_D, X_FR, X_N };
static const esp_gatts_attr_db_t DB_XA[X_N] = {SVC128(U_XA), DECL(P_W), V128(U_XA_FR)};
enum { O_SVC, O_CTRL_D, O_CTRL, O_CTRL_CCC, O_DATA_D, O_DATA, O_N };
static const esp_gatts_attr_db_t DB_OTA[O_N] = {
    SVC128(U_OTA), DECL(P_RWN), V128(U_OTA_CTRL), CCC(s_ccc_ota), DECL(P_W), V128(U_OTA_DATA)};
enum { L_SVC, L_W_D, L_W, L_N };
static const esp_gatts_attr_db_t DB_LANE[L_N] = {SVC128(U_LANE), DECL(P_W), V128(U_LANE_W)};
enum { G_SVC, G_N = 1 + 6 * 2 };
static const esp_gatts_attr_db_t DB_GOFA[G_N] = {
    SVC16(U_GOFA), DECL(P_W), V16(U_G[0]), DECL(P_W), V16(U_G[1]), DECL(P_W), V16(U_G[2]),
    DECL(P_W), V16(U_G[3]), DECL(P_W), V16(U_G[4]), DECL(P_W), V16(U_G[5])};
enum { D_SVC, D_N = 1 + 4 * 2 };
static const esp_gatts_attr_db_t DB_DIS[D_N] = {
    SVC16(U_DIS), DECL(P_R), V16(U_D[0]), DECL(P_R), V16(U_D[1]), DECL(P_R), V16(U_D[2]), DECL(P_R), V16(U_D[3])};

enum { S_XA, S_HLP, S_OTA, S_LANE, S_GOFA, S_DIS, S_N };
static const struct { const esp_gatts_attr_db_t *db; uint8_t n; } TABS[S_N] = {
    {DB_XA, X_N}, {DB_HLP, H_N}, {DB_OTA, O_N}, {DB_LANE, L_N}, {DB_GOFA, G_N}, {DB_DIS, D_N}};
static uint16_t s_h[S_N][16];                 /* handle tung thuoc tinh, theo bang */
static int s_tab;                             /* bang dang tao */

/* ---------- trang thai ---------- */
#undef LINE_MAX
#define LINE_MAX 640
#define EV_RX    (1u << 0)
#define EV_TX    (1u << 1)
#define EV_UP    (1u << 2)
#define EV_DOWN  (1u << 3)
#define EV_GOFA  (1u << 4)
#define EV_GDOWN (1u << 5)
#define EV_GGAIN (1u << 6)
#define EV_ADV   (1u << 7)
#define NOCONN 0xFFFF

static TaskHandle_t s_task;
static StreamBufferHandle_t s_rx_sb;
static MessageBufferHandle_t s_tx_mb;
#define PK_MAX 260                            /* goi GOFA <= 128 byte, LANE / xADAS ngan */
typedef struct { uint16_t chr, len; uint8_t d[PK_MAX]; } gofa_pkt_t;
static QueueHandle_t s_gofa_q;
static esp_gatt_if_t s_if = ESP_GATT_IF_NONE;
static volatile int s_state;                  /* 0 chua len, 1 quang ba, 2 co ket noi, -1 loi */
static volatile int s_nconn;
static volatile uint16_t s_waze_conn = NOCONN, s_gofa_conn = NOCONN, s_ota_conn = NOCONN, s_xa_conn = NOCONN;
static struct { uint16_t conn, mtu; } s_mtu[3] = {{NOCONN, 23}, {NOCONN, 23}, {NOCONN, 23}};
static bool s_linked;                         /* Waze: da link_up (chi task ble) */
static bool s_gofa_up;                        /* GOFA da cham dich vu (chi task ble) */
static volatile bool s_adv_on, s_adv_gofa;
static uint8_t s_mac[6];
static uint8_t s_gofa_id[16];                 /* UUID dinh danh GOFA (little endian) */
static char s_gofa_name[16];
/* GOFA khong giu HUD: giu goi moi nhat tung loai, khi duoc giu HUD thi phat lai (nhu P4) */
#define HOLD_N 4
#define HOLD_MAX 160
static struct { uint16_t chr, len; uint8_t d[HOLD_MAX]; } s_hold[HOLD_N];

static void wake(uint32_t b) { if (s_task) xTaskNotify(s_task, b, eSetBits); }
static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static uint16_t mtu_of(uint16_t c)
{
    for (int i = 0; i < 3; i++)
        if (s_mtu[i].conn == c) return s_mtu[i].mtu;
    return 23;
}
static void mtu_set(uint16_t c, uint16_t m)
{
    for (int i = 0; i < 3; i++)
        if (s_mtu[i].conn == c || s_mtu[i].conn == NOCONN) { s_mtu[i].conn = c; s_mtu[i].mtu = m; return; }
}
static void mtu_del(uint16_t c)
{
    for (int i = 0; i < 3; i++)
        if (s_mtu[i].conn == c) { s_mtu[i].conn = NOCONN; s_mtu[i].mtu = 23; }
}

/* ---------- quang ba ---------- */
static esp_ble_adv_params_t s_advp = {
    .adv_int_min = 0x40, .adv_int_max = 0x60, .adv_type = ADV_TYPE_IND, .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL, .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY};
static volatile int s_adv_pending;            /* so goi (quang ba + tra loi quet) dang cho dat xong */

static int put(uint8_t *d, int n, uint8_t type, const void *v, int vl)
{
    if (n + 2 + vl > 31) return n;
    d[n++] = (uint8_t)(vl + 1);
    d[n++] = type;
    memcpy(d + n, v, vl);
    return n + vl;
}

static void adv_set(bool gofa)
{
    uint8_t d[31], r[31];
    int n = 0, rn = 0;
    const uint8_t fl = ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT;
    if (gofa) {                              /* GOFA: UUID dinh danh DAU TIEN, roi ten, roi Flags (dev GOFA 12/11) */
        n = put(d, n, ESP_BLE_AD_TYPE_128SRV_CMPL, s_gofa_id, 16);
        int nl = (int)strlen(s_gofa_name);
        if (n + 2 + nl + 3 <= 31) n = put(d, n, ESP_BLE_AD_TYPE_NAME_CMPL, s_gofa_name, nl);
        else rn = put(r, rn, ESP_BLE_AD_TYPE_NAME_CMPL, s_gofa_name, nl);
        n = put(d, n, ESP_BLE_AD_TYPE_FLAG, &fl, 1);
    } else {                                 /* Waze Mod: Flags + UUID HLP + ten (ten dai thi sang goi tra loi quet) */
        const char *nm = CONFIG_EVCARHUD_BLE_NAME;
        int nl = (int)strlen(nm);
        n = put(d, n, ESP_BLE_AD_TYPE_FLAG, &fl, 1);
        n = put(d, n, ESP_BLE_AD_TYPE_128SRV_CMPL, U_HLP, 16);
        if (n + 2 + nl <= 31) n = put(d, n, ESP_BLE_AD_TYPE_NAME_CMPL, nm, nl);
        else rn = put(r, rn, ESP_BLE_AD_TYPE_NAME_CMPL, nm, nl);
    }
    rn = put(r, rn, ESP_BLE_AD_TYPE_128SRV_CMPL, U_XA, 16);   /* xADAS HUD Link: UUID o goi tra loi quet */
    s_adv_pending = 2;
    esp_ble_gap_config_adv_data_raw(d, n);
    esp_ble_gap_config_scan_rsp_data_raw(r, rn);
}

static void gap_cb(esp_gap_ble_cb_event_t ev, esp_ble_gap_cb_param_t *p)
{
    switch (ev) {
    case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT:
    case ESP_GAP_BLE_SCAN_RSP_DATA_RAW_SET_COMPLETE_EVT:
        if (--s_adv_pending <= 0 && s_nconn < CONFIG_BTDM_CTRL_BLE_MAX_CONN) esp_ble_gap_start_advertising(&s_advp);
        break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
        s_adv_on = p->adv_start_cmpl.status == ESP_BT_STATUS_SUCCESS;
        if (!s_adv_on) ESP_LOGW(TAG, "khong quang ba duoc (%d)", p->adv_start_cmpl.status);
        if (s_state < 2) s_state = 1;
        break;
    case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT:
        s_adv_on = false;
        adv_set(s_adv_gofa);                 /* doi goi xong thi quang ba lai (ADV_DATA_*_SET_COMPLETE) */
        break;
    default:
        break;
    }
}

static void adv_flip(void)                     /* task ble moi 1 s: doi goi Waze <-> GOFA */
{
    if (s_nconn >= CONFIG_BTDM_CTRL_BLE_MAX_CONN || s_adv_pending > 0) return;
    s_adv_gofa = !s_adv_gofa;
    if (s_adv_on) esp_ble_gap_stop_advertising();       /* -> ADV_STOP_COMPLETE -> dat goi moi -> quang ba */
    else adv_set(s_adv_gofa);
}

/* ---------- ghi tu dien thoai ---------- */
static void lane_write(const uint8_t *d, size_t n)    /* nhu ble_link.c lane_access */
{
    char b[200];
    if (n >= sizeof b) return;
    memcpy(b, d, n);
    b[n] = 0;
    if (n >= 4 && !strncmp(b, "A1|", 3)) {
        const char *q = b;
        for (int k = 0; k < 9 && q; k++) { q = strchr(q, '|'); if (q) q++; }
        board_ui_lock();
        hlp_dash_lane(q ? atoi(q) : 0);
        board_ui_unlock();
        return;
    }
    if (n >= 4 && !strncmp(b, "S1|", 3)) {
        static int s_lim = -1;
        int k = atoi(b + 3);
        if (k != s_lim) {
            s_lim = k;
            board_ui_lock();
            if (k > 0) ui_set_speed_limit(k);
            board_ui_unlock();
        }
        return;
    }
    if (n >= 4 && !strncmp(b, "K1|", 3)) {
        char *e = NULL;
        long long u = strtoll(b + 3, &e, 10);
        int tz = (e && *e == '|') ? atoi(e + 1) : 7 * 60;
        if (u > 1700000000LL) {
            board_ui_lock();
            hlp_dash_lane_clock((int64_t)u, tz);
            board_ui_unlock();
        }
        return;
    }
    if (n < 4 || strncmp(b, "T1|", 3) != 0) return;
    int sec = -1;
    if (n > 5 && b[4] == '|' && b[5] >= '0' && b[5] <= '9') sec = atoi(b + 5);
    board_ui_lock();
    ui_tlight(b[3], sec);
    board_ui_unlock();
}

static int gofa_idx(uint16_t h)                /* handle -> ma dac tinh GOFA, 0 neu khong phai */
{
    for (int i = 0; i < 6; i++)
        if (h == s_h[S_GOFA][2 + i * 2]) return U_G[i];
    return 0;
}

#define CH_LANE 0xFFF1
#define CH_XA 0xFFF2
static void q_push(uint16_t ch, const uint8_t *d, size_t n)   /* task BTC: chep goi sang task ble xu ly */
{
    static gofa_pkt_t pk;                        /* chi task BTC goi */
    if (n > sizeof pk.d || !s_gofa_q) return;
    pk.chr = ch;
    pk.len = (uint16_t)n;
    memcpy(pk.d, d, n);
    if (xQueueSend(s_gofa_q, &pk, 0) != pdTRUE) ESP_LOGW(TAG, "hang doi BLE day, bo goi %04x", ch);
    wake(EV_GOFA);
}

/* tra ve ma loi ATT (0 = OK) */
static esp_gatt_status_t on_write(uint16_t conn, uint16_t h, const uint8_t *d, size_t n)
{
    if (h == s_h[S_HLP][H_TX]) {
        s_waze_conn = conn;
        if (n && xStreamBufferSend(s_rx_sb, d, n, 0) != n) ESP_LOGW(TAG, "bo dem nhan day, mat %u byte", (unsigned)n);
        wake(EV_RX);
        return ESP_GATT_OK;
    }
    if (h == s_h[S_HLP][H_RX_CCC]) {
        bool on = n >= 1 && (d[0] & 1);
        ESP_LOGI(TAG, "Waze Mod %s thong bao RX", on ? "bat" : "tat");
        if (on) s_waze_conn = conn;
        wake(on ? EV_UP : EV_DOWN);
        return ESP_GATT_OK;
    }
    if (h == s_h[S_XA][X_FR]) {             /* 30/11: chuyen sang task ble (ngan xep BTC nho, ve UI o day de tran) */
        s_xa_conn = conn;
        q_push(CH_XA, d, n);
        return ESP_GATT_OK;
    }
    if (h == s_h[S_OTA][O_CTRL] || h == s_h[S_OTA][O_DATA]) {
        s_ota_conn = conn;
        int rc = h == s_h[S_OTA][O_DATA] ? ota_ble_data(d, n) : ota_ble_ctrl(d, n);
        return (esp_gatt_status_t)rc;
    }
    if (h == s_h[S_OTA][O_CTRL_CCC]) { s_ota_conn = conn; return ESP_GATT_OK; }
    if (h == s_h[S_LANE][L_W]) { q_push(CH_LANE, d, n); return ESP_GATT_OK; }
    int g = gofa_idx(h);
    if (g) {
        if (n > PK_MAX) return ESP_GATT_INVALID_ATTR_LEN;
        s_gofa_conn = conn;
        q_push((uint16_t)g, d, n);
        return ESP_GATT_OK;
    }
    return ESP_GATT_OK;
}

static int on_read(uint16_t conn, uint16_t h, char *out, int cap)   /* do dai, -1 = khong co */
{
    if (h == s_h[S_HLP][H_CAPS]) return snprintf(out, cap, "%s", CAPS);
    if (h == s_h[S_OTA][O_CTRL]) { s_ota_conn = conn; return ota_ble_info(out, cap); }
    for (int i = 0; i < 4; i++) {
        if (h != s_h[S_DIS][2 + i * 2]) continue;
        s_gofa_conn = conn;
        wake(EV_GOFA);
        if (i == 3) { out[0] = 0; return 1; }  /* ma loi 0x2A3F: 0 = khong loi */
        const esp_app_desc_t *ad = esp_app_get_description();
        if (i == 0) return snprintf(out, cap, "G%s", ad ? ad->version : "1.0.0");
        return snprintf(out, cap, "%s", i == 1 ? "CYD-REV1" : "EVH28");
    }
    return -1;
}

static esp_gatt_rsp_t s_rsp;                    /* lon (~600 byte): chi task BTC dung */
static uint8_t *s_prep;
static uint16_t s_prep_h, s_prep_len;
#define PREP_MAX 600

static void gatts_cb(esp_gatts_cb_event_t ev, esp_gatt_if_t gif, esp_ble_gatts_cb_param_t *p)
{
    switch (ev) {
    case ESP_GATTS_REG_EVT:
        s_if = gif;
        s_tab = 0;
        esp_ble_gatts_create_attr_tab(TABS[0].db, gif, TABS[0].n, 0);
        break;
    case ESP_GATTS_CREAT_ATTR_TAB_EVT: {
        int k = p->add_attr_tab.svc_inst_id;
        if (p->add_attr_tab.status != ESP_GATT_OK || k >= S_N || p->add_attr_tab.num_handle != TABS[k].n) {
            ESP_LOGE(TAG, "tao bang GATT %d loi (0x%x)", k, p->add_attr_tab.status);
            s_state = -1;
            break;
        }
        memcpy(s_h[k], p->add_attr_tab.handles, TABS[k].n * sizeof(uint16_t));
        esp_ble_gatts_start_service(s_h[k][0]);
        if (++s_tab < S_N) {
            esp_ble_gatts_create_attr_tab(TABS[s_tab].db, gif, TABS[s_tab].n, (uint8_t)s_tab);
        } else {
            ESP_LOGI(TAG, "6 dich vu BLE san sang, bat dau quang ba Waze / GOFA");
            adv_set(false);
        }
        break;
    }
    case ESP_GATTS_CONNECT_EVT:
        s_nconn++;
        s_state = 2;
        mtu_set(p->connect.conn_id, 23);
        ESP_LOGI(TAG, "dien thoai noi BLE (conn %u, tong %d)", p->connect.conn_id, s_nconn);
        wake(EV_ADV);                           /* con cho: quang ba tiep cho app / may khac */
        break;
    case ESP_GATTS_DISCONNECT_EVT: {
        uint16_t c = p->disconnect.conn_id;
        if (s_nconn > 0) s_nconn--;
        if (!s_nconn) s_state = 1;
        mtu_del(c);
        ESP_LOGI(TAG, "dien thoai ngat BLE (conn %u, ly do 0x%x)", c, p->disconnect.reason);
        if (c == s_waze_conn) { s_waze_conn = NOCONN; wake(EV_DOWN); }
        if (c == s_gofa_conn) { s_gofa_conn = NOCONN; wake(EV_GDOWN); }
        if (c == s_xa_conn) { s_xa_conn = NOCONN; xadas_link_down(); }
        if (c == s_ota_conn) { s_ota_conn = NOCONN; ota_ble_disconnected(); }
        wake(EV_ADV);
        break;
    }
    case ESP_GATTS_MTU_EVT:
        mtu_set(p->mtu.conn_id, p->mtu.mtu);
        ESP_LOGI(TAG, "MTU %u (conn %u)", p->mtu.mtu, p->mtu.conn_id);
        break;
    case ESP_GATTS_READ_EVT: {
        if (!p->read.need_rsp) break;
        static char v[160];
        int n = on_read(p->read.conn_id, p->read.handle, v, sizeof v);
        memset(&s_rsp, 0, sizeof s_rsp);
        s_rsp.attr_value.handle = p->read.handle;
        s_rsp.attr_value.offset = p->read.offset;
        if (n < 0) n = 0;
        int off = p->read.offset, mx = mtu_of(p->read.conn_id) - 1;
        int len = off < n ? n - off : 0;
        if (len > mx) len = mx;
        if (len > 0) memcpy(s_rsp.attr_value.value, v + off, len);
        s_rsp.attr_value.len = (uint16_t)len;
        esp_ble_gatts_send_response(gif, p->read.conn_id, p->read.trans_id, ESP_GATT_OK, &s_rsp);
        break;
    }
    case ESP_GATTS_WRITE_EVT: {
        esp_gatt_status_t st = ESP_GATT_OK;
        if (p->write.is_prep) {                 /* ghi dai (qua MTU): gom lai, EXEC_WRITE moi xu ly */
            if (!s_prep) s_prep = malloc(PREP_MAX);
            if (!s_prep || p->write.offset + p->write.len > PREP_MAX) st = ESP_GATT_INVALID_ATTR_LEN;
            else {
                memcpy(s_prep + p->write.offset, p->write.value, p->write.len);
                s_prep_h = p->write.handle;
                if (p->write.offset + p->write.len > s_prep_len) s_prep_len = p->write.offset + p->write.len;
            }
            if (p->write.need_rsp) {
                memset(&s_rsp, 0, sizeof s_rsp);
                s_rsp.attr_value.handle = p->write.handle;
                s_rsp.attr_value.offset = p->write.offset;
                s_rsp.attr_value.len = p->write.len;
                s_rsp.attr_value.auth_req = ESP_GATT_AUTH_REQ_NONE;
                memcpy(s_rsp.attr_value.value, p->write.value, p->write.len);
                esp_ble_gatts_send_response(gif, p->write.conn_id, p->write.trans_id, st, &s_rsp);
            }
            break;
        }
        st = on_write(p->write.conn_id, p->write.handle, p->write.value, p->write.len);
        if (p->write.need_rsp) esp_ble_gatts_send_response(gif, p->write.conn_id, p->write.trans_id, st, NULL);
        break;
    }
    case ESP_GATTS_EXEC_WRITE_EVT:
        if (p->exec_write.exec_write_flag == ESP_GATT_PREP_WRITE_EXEC && s_prep && s_prep_len)
            on_write(p->exec_write.conn_id, s_prep_h, s_prep, s_prep_len);
        s_prep_len = 0;
        esp_ble_gatts_send_response(gif, p->exec_write.conn_id, p->exec_write.trans_id, ESP_GATT_OK, NULL);
        break;
    default:
        break;
    }
}

/* ---------- gui len dien thoai ---------- */
static void ble_tx(const char *line)             /* link.c goi (dang giu khoa UI): chi xep hang */
{
    size_t n = strlen(line);
    if (!s_tx_mb || n == 0 || n >= LINE_MAX) return;
    if (xMessageBufferSend(s_tx_mb, line, n, 0) == n) wake(EV_TX);
}

static void send_line(char *line, size_t n)
{
    uint16_t c = s_waze_conn;
    if (c == NOCONN || s_if == ESP_GATT_IF_NONE) return;
    line[n++] = '\n';
    size_t chunk = mtu_of(c) - 3;
    for (size_t off = 0; off < n; off += chunk) {
        size_t len = n - off < chunk ? n - off : chunk;
        esp_err_t e = ESP_FAIL;
        for (int k = 0; k < 4 && e != ESP_OK; k++) {
            e = esp_ble_gatts_send_indicate(s_if, c, s_h[S_HLP][H_RX], (uint16_t)len, (uint8_t *)line + off, false);
            if (e != ESP_OK) vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (e != ESP_OK) { ESP_LOGW(TAG, "gui thong bao loi %s", esp_err_to_name(e)); return; }
    }
}

static void ota_notify(const char *m)
{
    if (s_ota_conn == NOCONN || s_if == ESP_GATT_IF_NONE) return;
    esp_ble_gatts_send_indicate(s_if, s_ota_conn, s_h[S_OTA][O_CTRL], (uint16_t)strlen(m), (uint8_t *)m, false);
}

/* ---------- nhan / mat HUD (src_arb, trong khoa UI) ---------- */
static void waze_gain(void) { hlp_dash_on_connect(); }        /* xin lai du truong, Waze gui trang thai day du */
static void waze_lose(void) { hlp_dash_on_disconnect(); }
static void gofa_gain(void) { wake(EV_GGAIN); }               /* task ble: gofa_connected + phat lai goi da giu */
static void gofa_lose(void) { gofa_connected(false); }

static void gofa_apply(gofa_pkt_t *pk)            /* trong khoa UI */
{
    char sum[96];
    if (arb_data(UI_SRC_GOFA)) {
        gofa_handle(pk->chr, pk->d, pk->len, sum, sizeof sum);
        ESP_LOGI(TAG, "GOFA 0x%04X %u byte: %s", pk->chr, pk->len, sum);
        return;
    }
    int hi = pk->chr == 0x3030 ? 0 : pk->chr == 0x3031 ? 1 : pk->chr == 0x3038 ? 2 : pk->chr == 0x3039 ? 3 : -1;
    if (hi >= 0 && pk->len <= HOLD_MAX) {
        s_hold[hi].chr = pk->chr;
        s_hold[hi].len = pk->len;
        memcpy(s_hold[hi].d, pk->d, pk->len);
    }
}

static void ble_task(void *arg)
{
    (void)arg;
    static char line[LINE_MAX + 2];
    static uint8_t rx[256];
    static gofa_pkt_t pk;
    int64_t flip_at = 0;
    for (;;) {
        uint32_t ev = 0;
        xTaskNotifyWait(0, UINT32_MAX, &ev, pdMS_TO_TICKS(200));
        int64_t t = now_ms();
        if ((ev & EV_ADV) || t - flip_at >= 1000) {   /* quang ba xen ke Waze / GOFA moi 1 s */
            flip_at = t;
            adv_flip();
        }
        if ((ev & EV_DOWN) && s_linked) {
            s_linked = false;
            link_down(LINK_BLE);
            xStreamBufferReset(s_rx_sb);
            xMessageBufferReset(s_tx_mb);
            board_ui_lock();
            arb_conn(UI_SRC_WAZE, false);
            board_ui_unlock();
        }
        if ((ev & EV_UP) && !s_linked && s_waze_conn != NOCONN) {
            s_linked = true;
            link_up(LINK_BLE, ble_tx);           /* gui `dev`: Waze bat dau gui 4 lan/s */
            board_ui_lock();
            arb_conn(UI_SRC_WAZE, true);
            board_ui_unlock();
        }
        if ((ev & EV_GOFA) && !s_gofa_up && s_gofa_conn != NOCONN) {
            s_gofa_up = true;
            board_ui_lock();
            arb_conn(UI_SRC_GOFA, true);
            board_ui_unlock();
        }
        if ((ev & EV_GDOWN) && s_gofa_up) {
            s_gofa_up = false;
            board_ui_lock();
            arb_conn(UI_SRC_GOFA, false);
            board_ui_unlock();
            memset(s_hold, 0, sizeof s_hold);
        }
        if (ev & EV_GGAIN) {                     /* GOFA vua duoc giu HUD: bao noi + phat lai goi moi nhat */
            board_ui_lock();
            gofa_connected(true);
            for (int i = 0; i < HOLD_N; i++) {
                if (!s_hold[i].len) continue;
                char sum[96];
                gofa_handle(s_hold[i].chr, s_hold[i].d, s_hold[i].len, sum, sizeof sum);
                s_hold[i].len = 0;
            }
            board_ui_unlock();
        }
        while (s_gofa_q && xQueueReceive(s_gofa_q, &pk, 0) == pdTRUE) {
            if (pk.chr == CH_LANE) { lane_write(pk.d, pk.len); continue; }      /* tu khoa UI */
            if (pk.chr == CH_XA) { xadas_on_write(pk.d, pk.len); continue; }
            board_ui_lock();
            gofa_apply(&pk);
            board_ui_unlock();
        }
        size_t n;
        while ((n = xStreamBufferReceive(s_rx_sb, rx, sizeof rx, 0)) > 0) {
            if (!s_linked) continue;
            board_ui_lock();
            if (arb_data(UI_SRC_WAZE)) link_rx(LINK_BLE, rx, n, false);
            board_ui_unlock();
        }
        while ((n = xMessageBufferReceive(s_tx_mb, line, LINE_MAX, 0)) > 0) send_line(line, n);
    }
}

static void gofa_setup(void)
{
    esp_read_mac(s_mac, ESP_MAC_BT);
    snprintf(s_gofa_name, sizeof s_gofa_name, "HUD_%02X%02X", s_mac[4], s_mac[5]);
    uint8_t be[16] = {0};
    const char *q = CONFIG_EVCARHUD_GOFA_UUID_PREFIX;
    int k = 0;
    for (; *q && k < 10; q++) {
        if (*q == '-') continue;
        char hs[3] = {q[0], q[1], 0};
        if (!q[1]) break;
        be[k++] = (uint8_t)strtol(hs, NULL, 16);
        q++;
    }
    memcpy(be + 10, s_mac, 6);
    for (int i = 0; i < 16; i++) s_gofa_id[i] = be[15 - i];
    ESP_LOGI(TAG, "GOFA: ten %s, MAC %02X:%02X:%02X:%02X:%02X:%02X", s_gofa_name, s_mac[0], s_mac[1], s_mac[2], s_mac[3],
             s_mac[4], s_mac[5]);
}

void ble_bd_start(void)
{
    if (s_task) return;
    s_rx_sb = xStreamBufferCreate(2048, 1);
    s_tx_mb = xMessageBufferCreate(2048);
    s_gofa_q = xQueueCreate(8, sizeof(gofa_pkt_t));   /* GOFA + LANE + xADAS */
    if (!s_rx_sb || !s_tx_mb || !s_gofa_q) { s_state = -1; ESP_LOGE(TAG, "thieu RAM cho BLE"); return; }
    gofa_setup();
    board_ui_lock();
    arb_hooks(UI_SRC_WAZE, waze_gain, waze_lose);
    arb_hooks(UI_SRC_GOFA, gofa_gain, gofa_lose);
    board_ui_unlock();
    ota_set_notify(ota_notify);
    if (xTaskCreate(ble_task, "ble_bd", 6144, NULL, 4, &s_task) != pdPASS) { s_task = NULL; s_state = -1; return; }
    esp_err_t e = esp_ble_gap_register_callback(gap_cb);
    if (e == ESP_OK) e = esp_ble_gatts_register_callback(gatts_cb);
    if (e == ESP_OK) e = esp_ble_gatts_app_register(0x55);
    if (e == ESP_OK) e = esp_ble_gatt_set_local_mtu(247);
    if (e != ESP_OK) { s_state = -1; ESP_LOGE(TAG, "BLE loi: %s", esp_err_to_name(e)); }
}

int ble_bd_state(void) { return s_state; }

#else

void ble_bd_start(void) {}
int ble_bd_state(void) { return 0; }

#endif
