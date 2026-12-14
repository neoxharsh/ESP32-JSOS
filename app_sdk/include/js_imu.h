/*
 * M5Stack QuickJS OS — 6-axis IMU (js_imu)
 *
 * Driver for the Fire's onboard MPU6886 (I2C 0x68); the same init sequence
 * and data registers work for the older MPU6050, so external units at
 * 0x68/0x69 work too.
 *
 *   imu.setup(addr?)        init sensor (default: auto-detect 0x68, then 0x69)
 *   imu.read()              -> {ax, ay, az (g), gx, gy, gz (deg/s), temp (C)}
 *   imu.whoami()            -> raw WHO_AM_I register value
 *
 * Range: accel ±8 g, gyro ±2000 deg/s (M5Stack default).
 */

#ifndef JS_IMU_H
#define JS_IMU_H

#include <stdbool.h>
#include "quickjs.h"

void js_imu_init(JSContext *ctx);
bool js_imu_setup_raw(int addr);
bool js_imu_read_raw(float *ax, float *ay, float *az,
                     float *gx, float *gy, float *gz, float *temp);

#endif /* JS_IMU_H */
