/*
 * M5Stack QuickJS OS — Generic SPI master (see js_spi.h)
 */

#include <string.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "driver/spi_master.h"

#include "js_spi.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-spi";

#define SPI_MAX_XFER 4096

static spi_device_handle_t s_dev = NULL;
static spi_host_device_t s_host = SPI3_HOST;
static bool s_bus_owned = false;   /* did we initialize this host? */

static JSValue js_spi_setup(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsObject(argv[0]))
        return JS_ThrowTypeError(ctx, "spi.setup({mosi, miso, sclk, cs, hz?, mode?, host?})");
    JSValue opts = argv[0];

    int mosi = -1, miso = -1, sclk = -1, cs = -1;
    int hz = 1000000, mode = 0, host = 3;
#define GETOPT(name, dst) do { \
        JSValue v = JS_GetPropertyStr(ctx, opts, name); \
        if (!JS_IsUndefined(v)) JS_ToInt32(ctx, &(dst), v); \
        JS_FreeValue(ctx, v); \
    } while (0)
    GETOPT("mosi", mosi);
    GETOPT("miso", miso);
    GETOPT("sclk", sclk);
    GETOPT("cs",   cs);
    GETOPT("hz",   hz);
    GETOPT("mode", mode);
    GETOPT("host", host);
#undef GETOPT

    if (mosi < 0 || sclk < 0 || cs < 0)
        return JS_ThrowTypeError(ctx, "spi.setup: mosi, sclk and cs are required");

    /* Close any previous device/bus. */
    if (s_dev) {
        spi_bus_remove_device(s_dev);
        s_dev = NULL;
    }
    if (s_bus_owned) {
        spi_bus_free(s_host);
        s_bus_owned = false;
    }

    s_host = (host == 2) ? SPI2_HOST : SPI3_HOST;

    spi_bus_config_t bc = {
        .mosi_io_num = mosi,
        .miso_io_num = (miso >= 0) ? miso : -1,
        .sclk_io_num = sclk,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SPI_MAX_XFER,
    };
    esp_err_t err = s_bus_owned ? ESP_OK : spi_bus_initialize(s_host, &bc, SPI_DMA_CH_AUTO);
    if (!s_bus_owned && err != ESP_OK) {
        /* Host already initialized by someone else (e.g. the display on
         * SPI2_HOST): reuse it without re-initializing. */
        if (err != ESP_ERR_INVALID_STATE)
            return JS_ThrowTypeError(ctx, "spi bus init failed");
    }
    s_bus_owned = (err == ESP_OK);

    spi_device_interface_config_t dc = {
        .clock_speed_hz = (hz > 0) ? hz : 1000000,
        .mode = mode & 3,
        .spics_io_num = cs,
        .queue_size = 1,
        .flags = 0,
    };
    if (spi_bus_add_device(s_host, &dc, &s_dev) != ESP_OK) {
        s_dev = NULL;
        return JS_ThrowTypeError(ctx, "spi device add failed");
    }

    ESP_LOGI(TAG, "SPI%d up: mosi=%d miso=%d sclk=%d cs=%d @ %d Hz mode %d",
             (int)s_host, mosi, miso, sclk, cs, hz, mode);
    return JS_TRUE;
}

/* Read a JS array of numbers into a uint8_t buffer. Returns element count
 * (or -1 on error). */
static int js_arr_to_buf(JSContext *ctx, JSValueConst arr, uint8_t *buf, int max)
{
    JSValue lenv = JS_GetPropertyStr(ctx, arr, "length");
    int len = 0;
    JS_ToInt32(ctx, &len, lenv);
    JS_FreeValue(ctx, lenv);
    if (len < 0 || len > max) return -1;
    for (int i = 0; i < len; i++) {
        JSValue v = JS_GetPropertyUint32(ctx, arr, (uint32_t)i);
        int b = 0;
        JS_ToInt32(ctx, &b, v);
        JS_FreeValue(ctx, v);
        buf[i] = (uint8_t)b;
    }
    return len;
}

static JSValue js_buf_to_arr(JSContext *ctx, const uint8_t *buf, int len)
{
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < len; i++) {
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, JS_NewInt32(ctx, buf[i]));
    }
    return arr;
}

static JSValue js_spi_transfer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_dev || argc < 1 || !JS_IsArray(ctx, argv[0]))
        return JS_ThrowTypeError(ctx, "spi.transfer(txArray, rxLen?) — call spi.setup() first");

    uint8_t tx[SPI_MAX_XFER];
    int txlen = js_arr_to_buf(ctx, argv[0], tx, SPI_MAX_XFER);
    if (txlen < 0) return JS_ThrowTypeError(ctx, "spi.transfer: tx too long or bad values");

    int rxlen = txlen;
    if (argc >= 2) {
        if (JS_ToInt32(ctx, &rxlen, argv[1]) || rxlen < 0 || rxlen > SPI_MAX_XFER)
            return JS_ThrowTypeError(ctx, "spi.transfer: bad rxLen");
    }

    uint8_t *rx = heap_caps_malloc(rxlen ? rxlen : 1, MALLOC_CAP_8BIT);
    if (!rx) return JS_ThrowTypeError(ctx, "spi.transfer: OOM");
    memset(rx, 0, rxlen ? rxlen : 1);

    spi_transaction_t t = {
        .length = (size_t)(txlen > rxlen ? txlen : rxlen) * 8,
        .tx_buffer = (txlen > 0) ? tx : NULL,
        .rx_buffer = (rxlen > 0) ? rx : NULL,
    };
    esp_err_t err = spi_device_transmit(s_dev, &t);
    JSValue result;
    if (err != ESP_OK) {
        result = JS_ThrowTypeError(ctx, "spi transfer failed");
    } else {
        result = js_buf_to_arr(ctx, rx, rxlen);
    }
    heap_caps_free(rx);
    return result;
}

static JSValue js_spi_write(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_dev || argc < 1 || !JS_IsArray(ctx, argv[0]))
        return JS_ThrowTypeError(ctx, "spi.write(txArray) — call spi.setup() first");

    uint8_t tx[SPI_MAX_XFER];
    int txlen = js_arr_to_buf(ctx, argv[0], tx, SPI_MAX_XFER);
    if (txlen <= 0) return JS_ThrowTypeError(ctx, "spi.write: empty or bad array");

    spi_transaction_t t = {
        .length = (size_t)txlen * 8,
        .tx_buffer = tx,
    };
    if (spi_device_transmit(s_dev, &t) != ESP_OK)
        return JS_ThrowTypeError(ctx, "spi write failed");
    return JS_TRUE;
}

static JSValue js_spi_close(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (s_dev) { spi_bus_remove_device(s_dev); s_dev = NULL; }
    if (s_bus_owned) { spi_bus_free(s_host); s_bus_owned = false; }
    return JS_TRUE;
}

void js_spi_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("setup",    1, js_spi_setup),
        JS_CFUNC_DEF("transfer", 2, js_spi_transfer),
        JS_CFUNC_DEF("write",    1, js_spi_write),
        JS_CFUNC_DEF("close",    0, js_spi_close),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "spi", obj);
}
