/* Doc module GPS NMEA qua UART2 RX = IO35 (chi vao). Phan tich $GxRMC (fix, toc do, huong, gio, ngay) + $GxGGA (ve tinh, HDOP). */
#include "gps.h"
#include <stdlib.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define GPS_UART UART_NUM_2
#define GPS_RX 35
#define GPS_BAUD 9600

static const char *TAG = "gps";
static gps_info_t s_g;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* tach truong cach nhau dau phay (truong rong giu nguyen) */
static int split(char *s, char **f, int max)
{
    int n = 0;
    f[n++] = s;
    for (; *s && n < max; s++)
        if (*s == ',') { *s = 0; f[n++] = s + 1; }
    return n;
}

static double coord(const char *v, const char *h)
{
    if (!*v) return 0;
    double x = atof(v);
    int d = (int)(x / 100);
    double r = d + (x - d * 100) / 60.0;
    return (*h == 'S' || *h == 'W') ? -r : r;
}

static void sentence(char *l)
{
    /* l: "GPRMC,...*hh" (bo '$') */
    char *st = strchr(l, '*');
    if (!st || hexv(st[1]) < 0 || hexv(st[2]) < 0) return;
    uint8_t ck = 0;
    for (char *p = l; p < st; p++) ck ^= (uint8_t)*p;
    if (ck != (hexv(st[1]) << 4 | hexv(st[2]))) return;
    *st = 0;
    char *f[20];
    int n = split(l, f, 20);
    if (strlen(f[0]) != 5) return;
    const char *t = f[0] + 2;
    /* 30/11: tinh toan (atof / double) NGOAI vung khoa, chi chep ket qua trong vung khoa */
    gps_info_t g;
    portENTER_CRITICAL(&s_mux);
    g = s_g;
    portEXIT_CRITICAL(&s_mux);
    int what = 0;
    if (!strcmp(t, "RMC") && n >= 10) {
        what = 1;
        g.fix = f[2][0] == 'A';
        if (strlen(f[1]) >= 6) {
            g.hh = (f[1][0] - '0') * 10 + f[1][1] - '0';
            g.mm = (f[1][2] - '0') * 10 + f[1][3] - '0';
            g.ss = (f[1][4] - '0') * 10 + f[1][5] - '0';
        }
        if (g.fix) {
            g.lat = coord(f[3], f[4]);
            g.lon = coord(f[5], f[6]);
            g.kmh = *f[7] ? (float)atof(f[7]) * 1.852f : 0;
            if (*f[8]) g.course = (float)atof(f[8]);
        }
        if (strlen(f[9]) >= 6) {
            g.day = (f[9][0] - '0') * 10 + f[9][1] - '0';
            g.mon = (f[9][2] - '0') * 10 + f[9][3] - '0';
            g.year = 2000 + (f[9][4] - '0') * 10 + f[9][5] - '0';
        }
        g.at_ms = esp_timer_get_time() / 1000;
    } else if (!strcmp(t, "GGA") && n >= 9) {
        what = 2;
        g.sats = atoi(f[7]);
        g.hdop = *f[8] ? (float)atof(f[8]) : 0;
    }
    portENTER_CRITICAL(&s_mux);
    s_g.sentences++;
    if (what == 1) {
        s_g.fix = g.fix; s_g.hh = g.hh; s_g.mm = g.mm; s_g.ss = g.ss; s_g.lat = g.lat; s_g.lon = g.lon;
        s_g.kmh = g.kmh; s_g.course = g.course; s_g.day = g.day; s_g.mon = g.mon; s_g.year = g.year; s_g.at_ms = g.at_ms;
    } else if (what == 2) {
        s_g.sats = g.sats; s_g.hdop = g.hdop;
    }
    portEXIT_CRITICAL(&s_mux);
}

static void gps_task(void *arg)
{
    (void)arg;
    uint8_t buf[128];
    char line[100];
    int ln = -1;                       /* -1: cho '$' */
    int64_t sec_at = esp_timer_get_time() / 1000;
    uint32_t sec_bytes = 0;
    for (;;) {
        int n = uart_read_bytes(GPS_UART, buf, sizeof buf, pdMS_TO_TICKS(200));
        if (n > 0) {
            sec_bytes += n;
            for (int i = 0; i < n; i++) {
                char c = (char)buf[i];
                if (c == '$') { ln = 0; continue; }
                if (ln < 0) continue;
                if (c == '\r' || c == '\n') {
                    line[ln] = 0;
                    if (ln > 6) sentence(line);
                    ln = -1;
                } else if (ln < (int)sizeof line - 1) {
                    line[ln++] = c;
                } else {
                    ln = -1;
                }
            }
        }
        int64_t t = esp_timer_get_time() / 1000;
        if (t - sec_at >= 1000) {
            portENTER_CRITICAL(&s_mux);
            s_g.bytes += sec_bytes;
            s_g.bps = sec_bytes;
            if (t - s_g.at_ms > 3000) s_g.fix = false;   /* mat cau RMC (rut day / module tat) */
            portEXIT_CRITICAL(&s_mux);
            sec_bytes = 0;
            sec_at = t;
        }
    }
}

void gps_start(void)
{
    uart_config_t c = {
        .baud_rate = GPS_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t e = uart_driver_install(GPS_UART, 1024, 0, 0, NULL, 0);
    if (e == ESP_OK) e = uart_param_config(GPS_UART, &c);
    if (e == ESP_OK) e = uart_set_pin(GPS_UART, UART_PIN_NO_CHANGE, GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "UART GPS loi: %s", esp_err_to_name(e));
        return;
    }
    xTaskCreate(gps_task, "gps", 3072, NULL, 3, NULL);
    ESP_LOGI(TAG, "doc GPS: RX IO%d, %d baud", GPS_RX, GPS_BAUD);
}

void gps_get(gps_info_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_g;
    portEXIT_CRITICAL(&s_mux);
}

bool gps_speed(int *kmh)
{
    gps_info_t g;
    gps_get(&g);
    if (!g.fix || esp_timer_get_time() / 1000 - g.at_ms > 2500) return false;
    int v = (int)(g.kmh + 0.5f);
    if (v < 3) v = 0;                  /* dung yen: GPS troi vai km/h */
    *kmh = v;
    return true;
}
