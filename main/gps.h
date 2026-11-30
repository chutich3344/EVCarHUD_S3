#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Module GPS rieng (NEO-6M GY-GPS6MV2) cho ban 2.8 VML: TX module -> IO35 (giac P3), 9600 baud, NMEA.
 * VML khong gui toc do -> toc do / gio lay tu day khi co Fix. */
typedef struct {
    uint32_t bytes;          /* tong byte nhan */
    uint32_t bps;            /* byte nhan trong giay vua roi (0 = chua thay module / sai day) */
    uint32_t sentences;      /* cau NMEA hop le (checksum dung) */
    bool fix;                /* RMC 'A' */
    int sats;                /* GGA so ve tinh dang dung */
    float hdop;
    float kmh;               /* toc do (RMC) */
    float course;            /* huong (do) */
    double lat, lon;
    int hh, mm, ss;          /* gio UTC */
    int day, mon, year;
    int64_t at_ms;           /* luc nhan RMC cuoi */
} gps_info_t;

void gps_start(void);
void gps_get(gps_info_t *out);
bool gps_speed(int *kmh);    /* true: co Fix va RMC moi (< 2,5 s) */
