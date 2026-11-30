/* Ban 2.8 gop: Waze Mod / GOFA / LANE / xADAS qua BLE tren Bluedroid, chay chung SPP cua VietMap Live. Xem ble_bd.c. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void ble_bd_start(void);         /* goi SAU khi Bluedroid da bat (vml_link_start) */
int ble_bd_state(void);          /* 0 chua len, 1 dang quang ba, 2 co dien thoai noi BLE, -1 loi */

#ifdef __cplusplus
}
#endif
