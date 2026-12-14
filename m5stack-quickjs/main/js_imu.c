/*
 * M5Stack QuickJS OS — 6-axis IMU (js_imu)
 *
 * Supports both IMU chips that shipped in M5Stack Fires (the unit auto-
 * detects at setup):
 *   - SH200Q  @ 0x6C (Fire revision 2019.7; WHOAMI reg 0x30 == 0x18)
 *   - MPU6886 @ 0x68 (Fire revision 2019.8+; also drives external MPU6050
 *     units — same init sequence and data registers)
 *
 *   imu.setup(addr?)   init sensor (default: auto-detect 0x6C, 0x68, 0x69)
 *   imu.read()         -> {ax, ay, az (g), gx, gy, gz (deg/s), temp (C)}
 *   imu.whoami()       -> raw chip-ID register value
 *
 * Range: accel ±8 g, gyro ±2000 deg/s (M5Stack default).
 * Init sequences: M5Stack library (SH200Q.cpp / MPU6886.cpp).
 */

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "js_imu.h"
#include "js_i2c.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-imu";

typedef enum { CHIP_NONE = 0, CHIP_MPU, CHIP_SH200Q } imu_chip_t;

static imu_chip_t s_chip = CHIP_NONE;
static int s_addr = 0;
static float s_a_res = 8.0f / 32768.0f;    /* ±8 g */
static float s_g_res = 2000.0f / 32768.0f; /* ±2000 dps */

/* ================= MPU6886 / MPU6050 ================= */

#define MPU_REG_WHOAMI        0x75
#define MPU_REG_SMPLRT_DIV    0x19
#define MPU_REG_CONFIG        0x1A
#define MPU_REG_GYRO_CONFIG   0x1B
#define MPU_REG_ACCEL_CONFIG  0x1C
#define MPU_REG_ACCEL_CONFIG2 0x1D
#define MPU_REG_FIFO_EN       0x23
#define MPU_REG_INT_PIN_CFG   0x37
#define MPU_REG_INT_ENABLE    0x38
#define MPU_REG_ACCEL_XOUT_H  0x3B
#define MPU_REG_USER_CTRL     0x6A
#define MPU_REG_PWR_MGMT_1    0x6B

static bool mpu_write(uint8_t reg, uint8_t val)
{
    return js_i2c_write_reg((uint16_t)s_addr, reg, val) == ESP_OK;
}

static bool mpu_init(int addr)
{
    s_addr = addr;
    /* M5Stack MPU6886 init sequence (also valid for MPU6050). */
    if (!mpu_write(MPU_REG_PWR_MGMT_1, 0x00)) goto fail;  /* wake */
    vTaskDelay(1);
    if (!mpu_write(MPU_REG_PWR_MGMT_1, 0x80)) goto fail;  /* device reset */
    vTaskDelay(1);
    if (!mpu_write(MPU_REG_PWR_MGMT_1, 0x01)) goto fail;  /* PLL X-gyro clock */
    vTaskDelay(1);

    static const uint8_t seq[][2] = {
        { MPU_REG_ACCEL_CONFIG,  0x10 },  /* ±8 g */
        { MPU_REG_GYRO_CONFIG,   0x18 },  /* ±2000 dps */
        { MPU_REG_CONFIG,        0x01 },  /* DLPF */
        { MPU_REG_SMPLRT_DIV,    0x01 },
        { MPU_REG_INT_ENABLE,    0x00 },
        { MPU_REG_ACCEL_CONFIG2, 0x00 },
        { MPU_REG_USER_CTRL,     0x00 },
        { MPU_REG_FIFO_EN,       0x00 },
        { MPU_REG_INT_PIN_CFG,   0x22 },
        { MPU_REG_INT_ENABLE,    0x01 },
    };
    for (unsigned i = 0; i < countof(seq); i++) {
        if (!mpu_write(seq[i][0], seq[i][1])) goto fail;
    }
    s_chip = CHIP_MPU;
    s_a_res = 8.0f / 32768.0f;
    s_g_res = 2000.0f / 32768.0f;
    return true;
fail:
    s_addr = 0;
    s_chip = CHIP_NONE;
    return false;
}

/* ================= SH200Q ================= */

#define SH_REG_WHOAMI     0x30   /* == 0x18 */
#define SH_REG_ACC_CONFIG 0x0E
#define SH_REG_GYRO_CONFIG 0x0F
#define SH_REG_GYRO_DLPF  0x11
#define SH_REG_FIFO_CONFIG 0x12
#define SH_REG_ACC_RANGE  0x16
#define SH_REG_GYRO_RANGE 0x2B
#define SH_REG_OUT_ACC    0x00
#define SH_REG_OUT_GYRO   0x06
#define SH_REG_OUT_TEMP   0x0C
#define SH_REG_REG_SET1   0xBA
#define SH_REG_REG_SET2   0xCA
#define SH_REG_ADC_RESET  0xC2

static bool sh_write(uint8_t reg, uint8_t val)
{
    return js_i2c_write_reg(0x6C, reg, val) == ESP_OK;
}

static bool sh_read(uint8_t reg, uint8_t *val)
{
    return js_i2c_read_regs(0x6C, reg, val, 1) == ESP_OK;
}

static bool sh200q_init(int addr)
{
    s_addr = addr;

    uint8_t v;
    /* ADC (drive) reset: reg 0xC2 bit2 pulse */
    if (!sh_read(SH_REG_ADC_RESET, &v)) goto fail;
    if (!sh_write(SH_REG_ADC_RESET, v | 0x04)) goto fail;
    vTaskDelay(1);
    if (!sh_write(SH_REG_ADC_RESET, v & 0xFB)) goto fail;

    /* reg 0xD8 bit7 pulse */
    if (!sh_read(0xD8, &v)) goto fail;
    if (!sh_write(0xD8, v | 0x80)) goto fail;
    vTaskDelay(1);
    if (!sh_write(0xD8, v & 0x7F)) goto fail;

    /* reg 0x78: 0x61 then 0x00 */
    if (!sh_write(0x78, 0x61)) goto fail;
    vTaskDelay(1);
    if (!sh_write(0x78, 0x00)) goto fail;

    static const uint8_t seq[][2] = {
        { SH_REG_ACC_CONFIG,  0x91 },  /* acc ODR 256 Hz */
        { SH_REG_GYRO_CONFIG, 0x13 },  /* gyro ODR 500 Hz */
        { SH_REG_GYRO_DLPF,   0x03 },  /* gyro DLPF 50 Hz */
        { SH_REG_FIFO_CONFIG, 0x00 },  /* no FIFO */
        { SH_REG_ACC_RANGE,   0x01 },  /* ±8 g */
        { SH_REG_GYRO_RANGE,  0x00 },  /* ±2000 dps */
        { SH_REG_REG_SET1,    0xC0 },
    };
    for (unsigned i = 0; i < countof(seq); i++) {
        if (!sh_write(seq[i][0], seq[i][1])) goto fail;
    }

    /* ADC reset pulse #2: reg 0xCA bit4 */
    if (!sh_read(SH_REG_REG_SET2, &v)) goto fail;
    if (!sh_write(SH_REG_REG_SET2, v | 0x10)) goto fail;
    vTaskDelay(1);
    if (!sh_write(SH_REG_REG_SET2, v & 0xEF)) goto fail;
    vTaskDelay(2);

    s_chip = CHIP_SH200Q;
    s_a_res = 8.0f / 32768.0f;
    s_g_res = 2000.0f / 32768.0f;
    return true;
fail:
    s_addr = 0;
    s_chip = CHIP_NONE;
    return false;
}

/* ================= JS API ================= */

bool js_imu_setup_raw(int addr)
{
    if (addr == 0) {
        /* Auto-detect: SH200Q first (0x6C), then MPU family (0x68/0x69). */
        uint8_t id = 0;
        if (js_i2c_read_regs(0x6C, SH_REG_WHOAMI, &id, 1) == ESP_OK && id == 0x18 &&
            sh200q_init(0x6C)) {
            ESP_LOGI(TAG, "SH200Q at 0x6C");
            return true;
        }
        for (addr = 0x68; addr <= 0x69; addr++) {
            if (mpu_init(addr)) {
                ESP_LOGI(TAG, "MPU6886/6050 at 0x%02X", addr);
                return true;
            }
        }
        return false;
    }

    uint8_t id = 0;
    if (addr == 0x6C &&
        js_i2c_read_regs(0x6C, SH_REG_WHOAMI, &id, 1) == ESP_OK && id == 0x18 &&
        sh200q_init(0x6C)) {
        ESP_LOGI(TAG, "SH200Q at 0x6C");
        return true;
    }
    if (mpu_init(addr)) {
        ESP_LOGI(TAG, "MPU6886/6050 at 0x%02X", addr);
        return true;
    }
    return false;
}

static JSValue js_imu_setup(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int addr = 0;
    if (argc >= 1 && JS_ToInt32(ctx, &addr, argv[0]))
        return JS_ThrowTypeError(ctx, "imu.setup(addr?)");
    return JS_NewBool(ctx, js_imu_setup_raw(addr));
}

static JSValue js_imu_whoami(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_addr) return JS_NewInt32(ctx, -1);
    uint8_t id = 0;
    uint8_t reg = (s_chip == CHIP_SH200Q) ? SH_REG_WHOAMI : MPU_REG_WHOAMI;
    if (js_i2c_read_regs((uint16_t)s_addr, reg, &id, 1) != ESP_OK)
        return JS_NewInt32(ctx, -1);
    return JS_NewInt32(ctx, id);
}

bool js_imu_read_raw(float *out_ax, float *out_ay, float *out_az,
                     float *out_gx, float *out_gy, float *out_gz, float *out_temp)
{
    if (s_chip == CHIP_NONE) return false;

    int16_t ax, ay, az, gx, gy, gz;
    float temp;

    if (s_chip == CHIP_SH200Q) {
        uint8_t b[6];
        if (js_i2c_read_regs(0x6C, SH_REG_OUT_ACC, b, 6) != ESP_OK) return false;
        /* SH200Q data is little-endian (unlike the MPU family). */
        ax = (int16_t)((b[1] << 8) | b[0]);
        ay = (int16_t)((b[3] << 8) | b[2]);
        az = (int16_t)((b[5] << 8) | b[4]);
        if (js_i2c_read_regs(0x6C, SH_REG_OUT_GYRO, b, 6) != ESP_OK) return false;
        gx = (int16_t)((b[1] << 8) | b[0]);
        gy = (int16_t)((b[3] << 8) | b[2]);
        gz = (int16_t)((b[5] << 8) | b[4]);
        temp = 21.0f;
        if (out_temp) {
            uint8_t t[2];
            if (js_i2c_read_regs(0x6C, SH_REG_OUT_TEMP, t, 2) == ESP_OK) {
                temp = (int16_t)((t[1] << 8) | t[0]) / 333.87f + 21.0f;
            }
        }
    } else {
        uint8_t b[14];
        if (js_i2c_read_regs((uint16_t)s_addr, MPU_REG_ACCEL_XOUT_H, b, sizeof(b)) != ESP_OK)
            return false;
        ax = (int16_t)((b[0] << 8) | b[1]);
        ay = (int16_t)((b[2] << 8) | b[3]);
        az = (int16_t)((b[4] << 8) | b[5]);
        int16_t tp = (int16_t)((b[6] << 8) | b[7]);
        gx = (int16_t)((b[8] << 8) | b[9]);
        gy = (int16_t)((b[10] << 8) | b[11]);
        gz = (int16_t)((b[12] << 8) | b[13]);
        temp = tp / 326.8f + 25.0f;
    }

    if (out_ax) *out_ax = ax * s_a_res;
    if (out_ay) *out_ay = ay * s_a_res;
    if (out_az) *out_az = az * s_a_res;
    if (out_gx) *out_gx = gx * s_g_res;
    if (out_gy) *out_gy = gy * s_g_res;
    if (out_gz) *out_gz = gz * s_g_res;
    if (out_temp) *out_temp = temp;
    return true;
}

static JSValue js_imu_read(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (s_chip == CHIP_NONE)
        return JS_ThrowTypeError(ctx, "imu not initialized — call imu.setup()");

    float ax, ay, az, gx, gy, gz, temp;
    if (!js_imu_read_raw(&ax, &ay, &az, &gx, &gy, &gz, &temp))
        return JS_ThrowTypeError(ctx, "imu read failed");

    JSValue obj = JS_NewObject(ctx);
#define SET_F(name, val) JS_SetPropertyStr(ctx, obj, name, JS_NewFloat64(ctx, (val)))
    SET_F("ax", ax);
    SET_F("ay", ay);
    SET_F("az", az);
    SET_F("gx", gx);
    SET_F("gy", gy);
    SET_F("gz", gz);
    SET_F("temp", temp);
#undef SET_F
    return obj;
}

void js_imu_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("setup",  1, js_imu_setup),
        JS_CFUNC_DEF("read",   0, js_imu_read),
        JS_CFUNC_DEF("whoami", 0, js_imu_whoami),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "imu", obj);
}
