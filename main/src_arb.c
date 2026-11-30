/* Chon app giu HUD trong ban 2.8 gop (xem src_arb.h). */
#include "src_arb.h"
#include "dashboard.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "arb";
static const char *const NAME[ARB_N] = {"Waze", "GOFA", "VML"};
static const int IDLE_MS[ARB_N] = {4000, 8000, 10000};   /* Waze gui 4 lan/s; GOFA chi gui khi doi; VML moi giay khi chay */
static bool s_up[ARB_N];
static int64_t s_last[ARB_N];
static int s_owner = -1;
static bool s_manual;
static void (*s_gain[ARB_N])(void), (*s_lose[ARB_N])(void);

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void show(void)
{
    unsigned m = 0;
    for (int i = 0; i < ARB_N; i++)
        if (s_up[i]) m |= 1u << i;
    ui_set_links(m, s_owner, s_manual);
}

static void set_owner(int s)
{
    if (s == s_owner) return;
    int old = s_owner;
    ESP_LOGI(TAG, "HUD: %s -> %s%s", old >= 0 ? NAME[old] : "-", s >= 0 ? NAME[s] : "-", s_manual ? " (chon tay)" : "");
    if (old >= 0 && s_lose[old]) s_lose[old]();
    /* xoa chi dan / bien / canh bao cua app cu: app moi tu ve lai cua minh */
    ui_set_nav(false, 0, -1, 0, "", 0);
    ui_set_nav_icon(NULL);
    ui_set_alerts(NULL, 0);
    ui_set_alert_text("");
    ui_set_alert_icon(NULL);
    ui_set_limit_icon(NULL);
    s_owner = s;
    if (s >= 0) {
        ui_set_source(s);
        if (s_gain[s]) s_gain[s]();
    }
    show();
}

void arb_hooks(int src, void (*gain)(void), void (*lose)(void))
{
    if (src < 0 || src >= ARB_N) return;
    s_gain[src] = gain;
    s_lose[src] = lose;
}

static int best_other(int not)
{
    int b = -1;
    for (int i = 0; i < ARB_N; i++)
        if (i != not && s_up[i] && (b < 0 || s_last[i] > s_last[b])) b = i;
    return b;
}

void arb_conn(int src, bool up)
{
    if (src < 0 || src >= ARB_N || s_up[src] == up) return;
    s_up[src] = up;
    ESP_LOGI(TAG, "%s %s", NAME[src], up ? "noi" : "ngat");
    if (up) {
        s_last[src] = 0;                                    /* chua gui gi: chua tinh la "dang gui" */
        if (s_owner < 0) set_owner(src);
    } else if (src == s_owner) {
        s_manual = false;
        set_owner(best_other(src));
    }
    show();
}

bool arb_data(int src)
{
    if (src < 0 || src >= ARB_N) return false;
    int64_t t = now_ms();
    s_last[src] = t;
    if (!s_up[src]) arb_conn(src, true);
    if (src == s_owner) return true;
    bool take = s_owner < 0 || !s_up[s_owner] || (!s_manual && t - s_last[s_owner] > IDLE_MS[s_owner]);
    if (take) set_owner(src);
    return take;
}

int arb_owner(void) { return s_owner; }
bool arb_up(int src) { return src >= 0 && src < ARB_N && s_up[src]; }

void arb_next(void)
{
    for (int k = 1; k <= ARB_N; k++) {
        int i = ((s_owner < 0 ? 0 : s_owner) + k) % ARB_N;
        if (s_up[i] && i != s_owner) {
            s_manual = true;
            set_owner(i);
            ui_toast(i == 0 ? "Chuyển sang Waze" : i == 1 ? "Chuyển sang GOFA" : "Chuyển sang VietMap Live");
            return;
        }
    }
    ui_toast(s_owner >= 0 ? "Chỉ có 1 app đang nối HUD" : "Chưa có app nào nối HUD");
}
