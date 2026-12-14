/*
 * M5Stack QuickJS OS — Bluetooth LE (js_ble, NimBLE)
 *
 *   ble.init()              start the BLE stack (auto-called by scan/connect)
 *   ble.ready()             -> bool (stack up and synced)
 *   ble.startScan(ms?)      scan for ms (default 5000; 0 = until stopScan)
 *   ble.scanBusy()          -> bool
 *   ble.stopScan()
 *   ble.scanResults()       -> [{address, rssi, name}, ...] or null
 *   ble.connect(addrStr)    connect to "AA:BB:CC:DD:EE:FF"
 *   ble.disconnect()
 *   ble.status()            -> {state, address}  state: off|ready|scanning|
 *                                  connecting|connected|idle
 *
 * Note: BLE shares the 2.4 GHz radio with the Wi-Fi transfer AP — scanning
 * may briefly interrupt AP throughput (coexistence handles arbitration).
 */

#ifndef JS_BLE_H
#define JS_BLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "quickjs.h"

void js_ble_init(JSContext *ctx);
bool js_ble_connected(void);
bool js_ble_gatt_ready(void);
int js_ble_write_raw(const char *uuid_str, const uint8_t *data, size_t len, bool no_resp);

#endif /* JS_BLE_H */
