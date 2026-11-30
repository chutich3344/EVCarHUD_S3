/* Xem sdlog.h. Chi dung trong ban VML (2.8 gop): cam ung XPT2046 doi sang bit-bang (board.c) de nhuong bus SPI3 cho the nho. */
#include "sdlog.h"
#include "sdkconfig.h"
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

#define SD_CS 5
#define SD_SCK 18
#define SD_MOSI 23
#define SD_MISO 19
#define SD_HOST SPI3_HOST
#define MNT "/sd"
#define RING 4096

static const char *TAG = "sdlog";
static char s_ring[RING];
static volatile uint32_t s_w, s_r;                  /* chi so tang dan, vi tri = % RING */
static volatile unsigned s_lost;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int s_state;
static char s_name[32];
static FILE *s_f;
static vprintf_like_t s_old;
static TaskHandle_t s_task;

static void put(const char *d, size_t n)
{
    if (s_state < 0) return;
    portENTER_CRITICAL_SAFE(&s_mux);
    if (s_w - s_r + n > RING) {
        s_lost += n;
    } else {
        for (size_t i = 0; i < n; i++) s_ring[(s_w + i) % RING] = d[i];
        s_w += n;
    }
    portEXIT_CRITICAL_SAFE(&s_mux);
}

static int stamp(char *b, size_t n)
{
    uint32_t s = (uint32_t)(esp_timer_get_time() / 1000000);
    return snprintf(b, n, "%02u:%02u:%02u ", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
}

void sdlog_line(const char *fmt, ...)
{
    if (s_state < 0) return;
    char b[240];
    int o = stamp(b, sizeof b);
    va_list ap;
    va_start(ap, fmt);
    o += vsnprintf(b + o, sizeof b - o, fmt, ap);
    va_end(ap);
    if (o > (int)sizeof b - 2) o = sizeof b - 2;
    b[o++] = '\n';
    put(b, o);
}

static int log_hook(const char *fmt, va_list ap)     /* ESP_LOG: van in ra cong USB nhu cu, chep them vao the */
{
    va_list a2;
    va_copy(a2, ap);
    int r = s_old ? s_old(fmt, ap) : vprintf(fmt, ap);
    if (s_state >= 0) {
        char b[200];
        int n = vsnprintf(b, sizeof b, fmt, a2);
        if (n > (int)sizeof b - 1) { n = sizeof b - 1; b[n - 1] = '\n'; }
        int k = 0;                                   /* bo ma mau ESC[..m */
        for (int i = 0; i < n; i++) {
            if (b[i] == 0x1b) { while (i < n && b[i] != 'm') i++; continue; }
            b[k++] = b[i];
        }
        if (k > 0) put(b, k);
    }
    va_end(a2);
    return r;
}

static void sd_task(void *arg)
{
    (void)arg;
    static char c[512];
    int64_t sync_at = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));
        for (;;) {
            uint32_t n = 0;
            portENTER_CRITICAL(&s_mux);
            uint32_t r = s_r, w = s_w;
            portEXIT_CRITICAL(&s_mux);
            n = w - r;
            if (!n) break;
            if (n > sizeof c) n = sizeof c;
            for (uint32_t i = 0; i < n; i++) c[i] = s_ring[(r + i) % RING];
            portENTER_CRITICAL(&s_mux);
            s_r = r + n;
            portEXIT_CRITICAL(&s_mux);
            if (s_f && fwrite(c, 1, n, s_f) != n) {
                ESP_LOGW(TAG, "ghi the loi: ngung ghi");
                fclose(s_f);
                s_f = NULL;
                s_state = -1;
            }
        }
        int64_t t = esp_timer_get_time() / 1000;
        if (s_f && t - sync_at >= 2000) {             /* xuong the that: rut dien chi mat ~2 s cuoi */
            sync_at = t;
            fflush(s_f);
            fsync(fileno(s_f));
        }
    }
}

static int next_index(void)
{
    int mx = 0;
    DIR *d = opendir(MNT "/HUDLOG");
    if (!d) return 1;
    struct dirent *e;
    while ((e = readdir(d))) {
        const char *s = e->d_name;
        if ((s[0] == 'L' || s[0] == 'l') && strlen(s) >= 5) {
            int k = atoi(s + 1);
            if (k > mx) mx = k;
        }
    }
    closedir(d);
    return mx + 1 > 9999 ? 1 : mx + 1;
}

bool sdlog_start(void)
{
    if (s_task) return s_state > 0;
    spi_bus_config_t bus = {
        .mosi_io_num = SD_MOSI,
        .miso_io_num = SD_MISO,
        .sclk_io_num = SD_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    esp_err_t e = spi_bus_initialize(SD_HOST, &bus, SPI_DMA_CH_AUTO);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "khong mo duoc bus SPI the nho: %s", esp_err_to_name(e));
        s_state = -1;
        return false;
    }
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SD_HOST;
    host.max_freq_khz = 10000;
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.gpio_cs = SD_CS;
    dev.host_id = SD_HOST;
    esp_vfs_fat_sdmmc_mount_config_t mc = {.format_if_mount_failed = false, .max_files = 2, .allocation_unit_size = 0};
    sdmmc_card_t *card = NULL;
    e = esp_vfs_fat_sdspi_mount(MNT, &host, &dev, &mc, &card);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "khong co the nho / the khong doc duoc (%s): bo qua ghi the", esp_err_to_name(e));
        spi_bus_free(SD_HOST);
        s_state = -1;
        return false;
    }
    mkdir(MNT "/HUDLOG", 0777);
    int k = next_index();
    snprintf(s_name, sizeof s_name, MNT "/HUDLOG/L%04d.TXT", k);
    s_f = fopen(s_name, "w");
    if (!s_f) {
        ESP_LOGW(TAG, "khong tao duoc %s", s_name);
        s_state = -1;
        return false;
    }
    setvbuf(s_f, NULL, _IOFBF, 1024);
    s_state = 1;
    if (xTaskCreate(sd_task, "sdlog", 3072, NULL, 2, &s_task) != pdPASS) {
        fclose(s_f);
        s_f = NULL;
        s_state = -1;
        return false;
    }
    s_old = esp_log_set_vprintf(log_hook);
    ESP_LOGI(TAG, "ghi log ra the: %s (the %u MB)", s_name,
             (unsigned)((uint64_t)card->csd.capacity * card->csd.sector_size / (1024 * 1024)));
    return true;
}

int sdlog_state(void) { return s_state; }
const char *sdlog_file(void) { return s_name[0] ? s_name + 4 : ""; }
unsigned sdlog_lost(void) { return s_lost; }
