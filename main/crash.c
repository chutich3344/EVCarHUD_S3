/* Xem crash.h. Bat esp_panic_handler bang -Wl,--wrap (CMakeLists): luu ly do, task, PC + 8 tang goi vao RTC_NOINIT. */
#include "crash.h"
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_debug_helpers.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_cpu_utils.h"
#include "esp_cpu.h"
#include "esp_private/panic_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "xtensa_context.h"

#define CR_MAGIC 0x45564352u
#define BT_N 8

typedef struct {
    uint32_t magic;
    uint32_t stage, bad, armed, hung, note;
    char reason[40], detail[88], task[16];
    uint32_t pc[BT_N];
    uint32_t sum;
} crash_rec_t;

static RTC_NOINIT_ATTR crash_rec_t s_cr;    /* con nguyen qua khoi dong lai mem (panic / watchdog) */
static crash_rec_t s_prev;                  /* ban sao luc khoi dong */
static bool s_have;
static const char *TAG = "crash";

extern char *g_panic_abort_details;
extern void __real_esp_panic_handler(panic_info_t *info);

static void IRAM_ATTR cpy(char *d, const char *s, int n)
{
    int i = 0;
    if (s)
        for (; i < n - 1 && s[i]; i++) d[i] = s[i];
    d[i] = 0;
}

void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
    if (s_cr.armed == CR_MAGIC) {
        s_cr.magic = CR_MAGIC;
        cpy(s_cr.reason, info->reason ? info->reason : "abort", sizeof s_cr.reason);
        cpy(s_cr.detail, g_panic_abort_details ? g_panic_abort_details : info->description, sizeof s_cr.detail);
        int core = info->core;
        if (core < 0 || core >= portNUM_PROCESSORS) core = (int)esp_cpu_get_core_id();   /* khong de assert long trong panic */
        TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(core);
        cpy(s_cr.task, t ? pcTaskGetName(t) : "-", sizeof s_cr.task);
        memset(s_cr.pc, 0, sizeof s_cr.pc);
        const XtExcFrame *f = (const XtExcFrame *)info->frame;
        if (f) {
            esp_backtrace_frame_t bt = {.pc = f->pc, .sp = f->a1, .next_pc = f->a0, .exc_frame = f};
            s_cr.pc[0] = esp_cpu_process_stack_pc(bt.pc);
            for (int i = 1; i < BT_N && bt.next_pc; i++) {
                if (!esp_backtrace_get_next_frame(&bt)) break;
                s_cr.pc[i] = esp_cpu_process_stack_pc(bt.pc);
            }
        }
    }
    __real_esp_panic_handler(info);
}

void crash_boot(void)
{
    esp_reset_reason_t rr = esp_reset_reason();
    bool crashed = rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT ||
                   (rr == ESP_RST_SW && s_cr.armed == CR_MAGIC && s_cr.hung == CR_MAGIC);   /* tu khoi dong lai vi treo */
    if (s_cr.armed != CR_MAGIC || rr == ESP_RST_POWERON || rr == ESP_RST_BROWNOUT) {   /* moi cap nguon: RAM RTC rac */
        memset(&s_cr, 0, sizeof s_cr);
        s_cr.armed = CR_MAGIC;
    }
    if (crashed) {
        s_cr.bad++;
        s_prev = s_cr;
        s_have = true;
        if (s_cr.magic != CR_MAGIC) {                      /* watchdog khong qua panic handler */
            snprintf(s_prev.reason, sizeof s_prev.reason, "%s", rr == ESP_RST_SW ? "Treo" : rr == ESP_RST_TASK_WDT ? "Task watchdog"
                     : rr == ESP_RST_INT_WDT ? "Interrupt watchdog" : rr == ESP_RST_WDT ? "Watchdog" : "Panic");
        }
    } else if (rr == ESP_RST_SW && s_cr.armed == CR_MAGIC && s_cr.note == CR_MAGIC) {   /* firmware tu khoi dong lai co chu y */
        s_prev = s_cr;
        s_have = true;
    } else {
        s_cr.bad = 0;
    }
    s_cr.note = 0;
    s_cr.magic = 0;
    s_cr.hung = 0;
    s_cr.stage = 0;
    if (s_have) {
        char b[300];
        crash_text(b, sizeof b);
        ESP_LOGE(TAG, "%s", b);
    }
}

/* ---- canh treo (task esp_timer, moi 5 s) ---- */
#include "board.h"
#include "esp_timer.h"
static void hang(const char *why)
{
    snprintf(s_cr.reason, sizeof s_cr.reason, "%s", why);
    snprintf(s_cr.detail, sizeof s_cr.detail, "khoa UI dang o task %s, RAM %u KB", board_ui_holder(),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    snprintf(s_cr.task, sizeof s_cr.task, "%s", board_ui_holder());
    memset(s_cr.pc, 0, sizeof s_cr.pc);
    s_cr.magic = CR_MAGIC;
    s_cr.hung = CR_MAGIC;
    ESP_LOGE(TAG, "%s (%s): khoi dong lai", s_cr.reason, s_cr.detail);
    esp_restart();
}
static void watch_cb(void *arg)
{
    (void)arg;
    static uint32_t last, same;
    uint32_t b = board_lvgl_beat();
    same = b == last ? same + 1 : 0;
    last = b;
    int64_t up = esp_timer_get_time() / 1000000;
    if (same >= 3) hang("Treo: man hinh dung 15 s");
    if (up >= 40 && s_cr.stage < 20) hang("Treo khi khoi dong");
    if (s_cr.stage == 30 && up >= 50) hang("Treo khi gan the nho");
}
void crash_watch_start(void)
{
    static esp_timer_handle_t t;
    if (t) return;
    esp_timer_create_args_t a = {.callback = watch_cb, .name = "canh_treo"};
    if (esp_timer_create(&a, &t) == ESP_OK) esp_timer_start_periodic(t, 5000000);
}

void crash_note(const char *why)
{
    snprintf(s_cr.reason, sizeof s_cr.reason, "%s", why);
    s_cr.note = CR_MAGIC;
}

int crash_bad_boots(void) { return (int)s_cr.bad; }
void crash_stage(int s) { s_cr.stage = (uint32_t)s; }
void crash_ok(void) { s_cr.bad = 0; }

bool crash_text(char *b, size_t n)
{
    if (!s_have) { if (n) b[0] = 0; return false; }
    if (s_prev.note == CR_MAGIC) return snprintf(b, n, "Lần trước HUD tự khởi động lại: %s", s_prev.reason), true;
    int o = snprintf(b, n, "Lỗi lần trước (sập liên tiếp %u): %s | %s | task %s | bước %u | PC",
                     (unsigned)s_prev.bad, s_prev.reason, s_prev.detail, s_prev.task[0] ? s_prev.task : "?",
                     (unsigned)s_prev.stage);
    for (int i = 0; i < BT_N && s_prev.pc[i] && o < (int)n - 12; i++) o += snprintf(b + o, n - o, " %08x", (unsigned)s_prev.pc[i]);
    return true;
}
