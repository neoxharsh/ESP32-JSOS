/*
 * M5Stack QuickJS OS — Display Bindings (ILI9342C, M5Stack Fire)
 *
 * Direct-SPI driver ported from the PROVEN working driver in
 * ~/Projects/ESP32-OS/m5stack_display/components/display/ili9342c.c
 * (verified on this exact panel on hardware, Dec 2026):
 *   SPI2_HOST @ 40 MHz, half-duplex, SPI mode 0
 *   MOSI=GPIO23, SCLK=GPIO18, CS=GPIO14, DC=GPIO27, RST=GPIO33, BL=GPIO32
 *   Landscape via MADCTL 0x08 (BGR only, NO mirror bits).
 *   VERIFIED ON HARDWARE (Dec 12): the panel's native orientation already
 *   matches the framebuffer coordinate system — setting MY (0x88, as the old
 *   scaffold "proven" config did) flipped the whole display vertically
 *   (menu upside-down, list at the bottom). Do NOT re-add MY/MX without
 *   checking on hardware first.
 *   CASET/PASET/RAMWR windowing; real DMA buffers for pixel streams
 *   (a NULL tx_buffer makes the SPI master SKIP the MOSI phase).
 *
 * Architecture: JS draws into a PSRAM framebuffer; display.flush()
 * streams it to the panel in chunks through an internal-RAM DMA bounce
 * buffer (the ESP32 SPI DMA cannot read PSRAM directly).
 *
 * This file replaces the earlier esp_lcd "panel probe" diagnostic
 * (FW_DISPLAY_VER 5), which looped forever inside js_display_hw_init()
 * and therefore never reached QuickJS boot. Backup of the probe:
 *   js_display.c.probe-diag-v5.bak
 */

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"

#include "js_display.h"
#include "js_image.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

JSValue js_display_flush(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_display_flush_rect(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);

/* LCD pin map + timing (proven on M5Stack Fire) */
#define PIN_NUM_MOSI 23
#define PIN_NUM_SCK  18
#define PIN_NUM_CS   14
#define PIN_NUM_DC   27
#define PIN_NUM_RST  33
#define PIN_NUM_BL   32

#define DISP_W 320
#define DISP_H 240

#define SPI_HOST     SPI2_HOST
#define SPI_CLOCK_HZ (40 * 1000 * 1000)

#define FLUSH_CHUNK_LINES 20  /* 20 x 320 x 2B = 12.8 KB DMA bounce buffer */

/* ILI9341-family commands */
#define CMD_SLEEP_OUT   0x11
#define CMD_DISPLAY_OFF 0x28
#define CMD_DISPLAY_ON  0x29
#define CMD_CASET       0x2A
#define CMD_PASET       0x2B
#define CMD_RAMWR       0x2C
#define CMD_MADCTL      0x36
#define CMD_COLMOD      0x3A

/* MADCTL bits */
#define MADCTL_MY  0x80
#define MADCTL_MX  0x40
#define MADCTL_MV  0x20
#define MADCTL_BGR 0x08

static const char *TAG = "js_display";

static spi_device_handle_t spi = NULL;
static bool display_ready = false;
static volatile bool s_bus_active = true;   /* false while the SD card owns SPI2 */
static uint8_t madctl = MADCTL_BGR;  /* 0x08: BGR only — panel native orientation is correct (see header) */

/* Framebuffer (RGB565) in PSRAM + internal-RAM DMA bounce buffer */
static uint16_t *g_fb = NULL;
static uint16_t *g_dma_buf = NULL;

/* ---------- Low-level SPI helpers (proven) ---------- */

static void lcd_cmd(uint8_t cmd)
{
    spi_transaction_t t = {};
    t.length = 8;
    t.flags = SPI_TRANS_USE_TXDATA;
    t.tx_data[0] = cmd;
    gpio_set_level(PIN_NUM_DC, 0);  /* command mode */
    spi_device_polling_transmit(spi, &t);
}

static void lcd_data(const uint8_t *data, size_t len)
{
    spi_transaction_t t = {};
    t.length = len * 8;
    t.tx_buffer = data;
    gpio_set_level(PIN_NUM_DC, 1);  /* data mode */
    spi_device_polling_transmit(spi, &t);
}

static void lcd_data_byte(uint8_t b)
{
    lcd_data(&b, 1);
}

/* Set the drawing window and issue RAMWR (0x2C) */
static void set_address_window(int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    lcd_cmd(CMD_CASET);
    uint8_t ca[4] = {
        (uint8_t)(x0 >> 8), (uint8_t)(x0 & 0xFF),
        (uint8_t)(x1 >> 8), (uint8_t)(x1 & 0xFF),
    };
    lcd_data(ca, 4);

    lcd_cmd(CMD_PASET);
    uint8_t pa[4] = {
        (uint8_t)(y0 >> 8), (uint8_t)(y0 & 0xFF),
        (uint8_t)(y1 >> 8), (uint8_t)(y1 & 0xFF),
    };
    lcd_data(pa, 4);

    lcd_cmd(CMD_RAMWR);
}

/* Push `len` RGB565 pixels; buffer must be DMA-capable (internal RAM) */
static void push_pixel_data(const uint16_t *pixels, size_t len)
{
    spi_transaction_t t = {};
    t.length = len * 16;
    t.tx_buffer = pixels;
    gpio_set_level(PIN_NUM_DC, 1);
    spi_device_polling_transmit(spi, &t);
}

/* ---------- Panel initialization (proven sequence) ---------- */

static void init_display(void)
{
    struct {
        uint8_t cmd;
        const uint8_t *data;
        uint8_t len;
    } init_cmds[] = {
        {0xCF, (const uint8_t[]){0x00, 0x83, 0x30}, 3},
        {0xED, (const uint8_t[]){0x64, 0x03, 0x12, 0x81}, 4},
        {0xE8, (const uint8_t[]){0x85, 0x10, 0x7A}, 3},
        {0xCB, (const uint8_t[]){0x39, 0x2C, 0x00, 0x34, 0x02}, 5},
        {0xF7, (const uint8_t[]){0x20}, 1},
        {0xEA, (const uint8_t[]){0x00, 0x00}, 2},
        {0xC0, (const uint8_t[]){0x23}, 1},   /* power control 1: VRH 4.6V */
        {0xC1, (const uint8_t[]){0x10}, 1},   /* power control 2 */
        {0xC5, (const uint8_t[]){0x3E, 0x28}, 2},  /* VCOM control */
        {0xC7, (const uint8_t[]){0x86}, 1},   /* VCOMH */
        {CMD_MADCTL, (const uint8_t[]){madctl}, 1},
        {CMD_COLMOD, (const uint8_t[]){0x55}, 1},  /* 16-bit RGB565 */
        {0xB1, (const uint8_t[]){0x00, 0x1B}, 2},  /* frame rate */
        {0xF2, (const uint8_t[]){0x00}, 1},   /* 3Gamma off */
        {0x26, (const uint8_t[]){0x01}, 1},   /* gamma set 1 */
        {0xE0, (const uint8_t[]){0x1F, 0x34, 0x2D, 0x15, 0x14, 0x0C, 0x47, 0x60, 0x75, 0x60, 0x29, 0x22, 0x1B, 0x13, 0x1F}, 15},
        {0xE1, (const uint8_t[]){0x1F, 0x44, 0x30, 0x17, 0x16, 0x0C, 0x45, 0x5A, 0x6D, 0x5A, 0x29, 0x23, 0x1B, 0x14, 0x1F}, 15},
    };

    for (size_t i = 0; i < countof(init_cmds); i++) {
        lcd_cmd(init_cmds[i].cmd);
        if (init_cmds[i].len) {
            lcd_data(init_cmds[i].data, init_cmds[i].len);
        }
    }

    lcd_cmd(CMD_SLEEP_OUT);
    vTaskDelay(pdMS_TO_TICKS(120));
    lcd_cmd(CMD_DISPLAY_ON);
    vTaskDelay(pdMS_TO_TICKS(20));
}

static void init_gpio(void)
{
    gpio_config_t io_conf = {};

    /* DC and RST as outputs */
    io_conf.pin_bit_mask = (1ULL << PIN_NUM_DC) | (1ULL << PIN_NUM_RST);
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&io_conf);

    /* Hardware reset pulse */
    gpio_set_level(PIN_NUM_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_NUM_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
}

static bool init_spi(void)
{
    spi_bus_config_t bus_cfg = {};
    bus_cfg.mosi_io_num = PIN_NUM_MOSI;
    bus_cfg.miso_io_num = -1;          /* write-only */
    bus_cfg.sclk_io_num = PIN_NUM_SCK;
    bus_cfg.quadwp_io_num = -1;
    bus_cfg.quadhd_io_num = -1;
    bus_cfg.max_transfer_sz = DISP_W * FLUSH_CHUNK_LINES * (int)sizeof(uint16_t);

    if (spi_bus_initialize(SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize SPI bus");
        return false;
    }

    spi_device_interface_config_t dev_cfg = {};
    dev_cfg.clock_speed_hz = SPI_CLOCK_HZ;
    dev_cfg.mode = 0;
    dev_cfg.spics_io_num = PIN_NUM_CS;
    dev_cfg.queue_size = 4;
    dev_cfg.flags = SPI_DEVICE_HALFDUPLEX;  /* write-only; full-duplex caps at 26.7MHz */

    if (spi_bus_add_device(SPI_HOST, &dev_cfg, &spi) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add SPI device");
        return false;
    }

    return true;
}

/* ------------- Text rendering (5x7 bitmap font) ------------- */

/* 5x7 bitmap font for printable ASCII (0x20-0x7E), COLUMN-major:
 * font_5x7[glyph][col] = one column of 7 row bits, bit 0 = top row.
 * (An earlier renderer read this table transposed -> garbled glyphs.) */
static const uint8_t font_5x7[95][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* space */
    {0x00,0x00,0x5F,0x00,0x00,0x00,0x00}, /* ! */
    {0x00,0x07,0x00,0x07,0x00,0x00,0x00}, /* " */
    {0x14,0x7F,0x14,0x7F,0x14,0x00,0x00}, /* # */
    {0x24,0x2A,0x7F,0x2A,0x12,0x00,0x00}, /* $ */
    {0x23,0x13,0x08,0x64,0x62,0x00,0x00}, /* % */
    {0x36,0x49,0x55,0x22,0x50,0x00,0x00}, /* & */
    {0x00,0x05,0x03,0x00,0x00,0x00,0x00}, /* ' */
    {0x00,0x1C,0x22,0x41,0x00,0x00,0x00}, /* ( */
    {0x00,0x41,0x22,0x1C,0x00,0x00,0x00}, /* ) */
    {0x14,0x08,0x3E,0x08,0x14,0x00,0x00}, /* * */
    {0x08,0x08,0x3E,0x08,0x08,0x00,0x00}, /* + */
    {0x00,0x50,0x30,0x00,0x00,0x00,0x00}, /* , */
    {0x08,0x08,0x08,0x08,0x08,0x00,0x00}, /* - */
    {0x00,0x60,0x60,0x00,0x00,0x00,0x00}, /* . */
    {0x20,0x10,0x08,0x04,0x02,0x00,0x00}, /* / */
    {0x3E,0x51,0x49,0x45,0x3E,0x00,0x00}, /* 0 */
    {0x00,0x42,0x7F,0x40,0x00,0x00,0x00}, /* 1 */
    {0x42,0x61,0x51,0x49,0x46,0x00,0x00}, /* 2 */
    {0x21,0x41,0x45,0x4B,0x31,0x00,0x00}, /* 3 */
    {0x18,0x14,0x12,0x7F,0x10,0x00,0x00}, /* 4 */
    {0x27,0x45,0x45,0x45,0x39,0x00,0x00}, /* 5 */
    {0x3C,0x4A,0x49,0x49,0x30,0x00,0x00}, /* 6 */
    {0x01,0x71,0x09,0x05,0x03,0x00,0x00}, /* 7 */
    {0x36,0x49,0x49,0x49,0x36,0x00,0x00}, /* 8 */
    {0x36,0x49,0x49,0x29,0x1E,0x00,0x00}, /* 9 */
    {0x00,0x36,0x36,0x00,0x00,0x00,0x00}, /* : */
    {0x00,0x56,0x36,0x00,0x00,0x00,0x00}, /* ; */
    {0x08,0x14,0x22,0x41,0x00,0x00,0x00}, /* < */
    {0x14,0x14,0x14,0x14,0x14,0x00,0x00}, /* = */
    {0x00,0x41,0x22,0x14,0x08,0x00,0x00}, /* > */
    {0x02,0x01,0x51,0x09,0x06,0x00,0x00}, /* ? */
    {0x32,0x49,0x79,0x41,0x3E,0x00,0x00}, /* @ */
    {0x7E,0x11,0x11,0x11,0x7E,0x00,0x00}, /* A */
    {0x7F,0x49,0x49,0x49,0x36,0x00,0x00}, /* B */
    {0x3E,0x41,0x41,0x41,0x22,0x00,0x00}, /* C */
    {0x7F,0x41,0x41,0x22,0x1C,0x00,0x00}, /* D */
    {0x7F,0x49,0x49,0x49,0x41,0x00,0x00}, /* E */
    {0x7F,0x09,0x09,0x09,0x01,0x00,0x00}, /* F */
    {0x3E,0x41,0x49,0x49,0x7A,0x00,0x00}, /* G */
    {0x7F,0x08,0x08,0x08,0x7F,0x00,0x00}, /* H */
    {0x00,0x41,0x7F,0x41,0x00,0x00,0x00}, /* I */
    {0x20,0x40,0x41,0x3F,0x01,0x00,0x00}, /* J */
    {0x7F,0x08,0x14,0x22,0x41,0x00,0x00}, /* K */
    {0x7F,0x40,0x40,0x40,0x40,0x00,0x00}, /* L */
    {0x7F,0x02,0x0C,0x02,0x7F,0x00,0x00}, /* M */
    {0x7F,0x04,0x08,0x10,0x7F,0x00,0x00}, /* N */
    {0x3E,0x41,0x41,0x41,0x3E,0x00,0x00}, /* O */
    {0x7F,0x09,0x09,0x09,0x06,0x00,0x00}, /* P */
    {0x3E,0x41,0x51,0x21,0x5E,0x00,0x00}, /* Q */
    {0x7F,0x09,0x19,0x29,0x46,0x00,0x00}, /* R */
    {0x46,0x49,0x49,0x49,0x31,0x00,0x00}, /* S */
    {0x01,0x01,0x7F,0x01,0x01,0x00,0x00}, /* T */
    {0x3F,0x40,0x40,0x40,0x3F,0x00,0x00}, /* U */
    {0x1F,0x20,0x40,0x20,0x1F,0x00,0x00}, /* V */
    {0x7F,0x20,0x18,0x20,0x7F,0x00,0x00}, /* W */
    {0x63,0x14,0x08,0x14,0x63,0x00,0x00}, /* X */
    {0x07,0x08,0x70,0x08,0x07,0x00,0x00}, /* Y */
    {0x61,0x51,0x49,0x45,0x43,0x00,0x00}, /* Z */
    {0x00,0x7F,0x41,0x41,0x00,0x00,0x00}, /* [ */
    {0x55,0x2A,0x55,0x2A,0x55,0x00,0x00}, /* backslash */
    {0x00,0x41,0x41,0x7F,0x00,0x00,0x00}, /* ] */
    {0x04,0x02,0x04,0x08,0x10,0x00,0x00}, /* ^ */
    {0x24,0x24,0x24,0x24,0x24,0x00,0x00}, /* _ */
    {0x00,0x01,0x02,0x04,0x00,0x00,0x00}, /* ` */
    {0x20,0x54,0x54,0x54,0x78,0x00,0x00}, /* a */
    {0x7F,0x48,0x44,0x44,0x38,0x00,0x00}, /* b */
    {0x38,0x44,0x44,0x44,0x20,0x00,0x00}, /* c */
    {0x38,0x44,0x44,0x48,0x7F,0x00,0x00}, /* d */
    {0x38,0x54,0x54,0x54,0x18,0x00,0x00}, /* e */
    {0x08,0x7E,0x09,0x01,0x02,0x00,0x00}, /* f */
    {0x0C,0x52,0x52,0x52,0x3E,0x00,0x00}, /* g */
    {0x7F,0x08,0x04,0x04,0x78,0x00,0x00}, /* h */
    {0x00,0x44,0x7D,0x40,0x00,0x00,0x00}, /* i */
    {0x20,0x40,0x44,0x3D,0x00,0x00,0x00}, /* j */
    {0x7F,0x10,0x28,0x44,0x00,0x00,0x00}, /* k */
    {0x00,0x41,0x7F,0x40,0x00,0x00,0x00}, /* l */
    {0x7C,0x04,0x18,0x04,0x78,0x00,0x00}, /* m */
    {0x7C,0x08,0x04,0x04,0x78,0x00,0x00}, /* n */
    {0x38,0x44,0x44,0x44,0x38,0x00,0x00}, /* o */
    {0xFC,0x24,0x24,0x24,0x18,0x00,0x00}, /* p */
    {0x18,0x24,0x24,0x18,0xFC,0x00,0x00}, /* q */
    {0x7C,0x08,0x04,0x04,0x08,0x00,0x00}, /* r */
    {0x48,0x54,0x54,0x54,0x20,0x00,0x00}, /* s */
    {0x04,0x3F,0x44,0x40,0x20,0x00,0x00}, /* t */
    {0x3C,0x40,0x40,0x20,0x7C,0x00,0x00}, /* u */
    {0x1C,0x20,0x40,0x20,0x1C,0x00,0x00}, /* v */
    {0x3C,0x40,0x30,0x40,0x3C,0x00,0x00}, /* w */
    {0x44,0x28,0x10,0x28,0x44,0x00,0x00}, /* x */
    {0x0C,0x50,0x50,0x50,0x3C,0x00,0x00}, /* y */
    {0x44,0x64,0x54,0x4C,0x44,0x00,0x00}, /* z */
    {0x00,0x0C,0x12,0x7F,0x02,0x00,0x00}, /* { */
    {0x00,0x00,0x7D,0x00,0x00,0x00,0x00}, /* | */
    {0x00,0x40,0x7E,0x12,0x30,0x00,0x00}, /* } */
    {0x00,0x08,0x04,0x08,0x10,0x00,0x00}, /* ~ */
};

/* ---------- Hardware init / flush ---------- */

void js_display_backlight_on(void)
{
    gpio_config_t bl_conf = {
        .pin_bit_mask = 1ULL << PIN_NUM_BL,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&bl_conf));
    gpio_set_level(PIN_NUM_BL, 1);
}

void js_display_hw_init(void)
{
    ESP_LOGI(TAG, "Initializing LCD (ILI9342C, direct SPI, proven config)...");

    init_gpio();

    if (!init_spi()) {
        return;
    }

    init_display();

    /* Framebuffer in PSRAM (320x240 RGB565 = 150 KB) */
    g_fb = heap_caps_calloc(DISP_W * DISP_H, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!g_fb) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM framebuffer!");
        return;
    }

    /* Internal-RAM DMA bounce buffer for flushes */
    g_dma_buf = heap_caps_malloc(DISP_W * FLUSH_CHUNK_LINES * sizeof(uint16_t), MALLOC_CAP_DMA);
    if (!g_dma_buf) {
        ESP_LOGE(TAG, "Failed to allocate DMA bounce buffer!");
        return;
    }

    display_ready = true;
    js_display_backlight_on();

    /* Push the initial black frame so the panel shows no noise */
    js_display_hw_flush();

    ESP_LOGI(TAG, "Display initialized successfully (320x240, framebuffer ready)");
}

/* Flush the whole PSRAM framebuffer to the panel in chunks through the
 * internal-RAM DMA bounce buffer. RAMWR auto-increments across chunk
 * transactions (CS toggling between chunks with no intervening command
 * is fine — proven in the working driver's fill path). */
/* Flush a sub-rectangle [x0..x0+w-1, y0..y0+h-1] from the PSRAM framebuffer
 * to the ILI9342C panel using ping-pong DMA halves inside g_dma_buf so CPU
 * PSRAM read+bswap overlaps with SPI DMA transmission (zero extra internal RAM). */
void js_display_hw_flush_rect(int x0, int y0, int w, int h)
{
    if (!display_ready || !g_fb || !g_dma_buf || !s_bus_active) return;

    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > DISP_W) w = DISP_W - x0;
    if (y0 + h > DISP_H) h = DISP_H - y0;
    if (w <= 0 || h <= 0) return;

    set_address_window(x0, y0, x0 + w - 1, y0 + h - 1);

    const int half_px = DISP_W * (FLUSH_CHUNK_LINES / 2);
    uint16_t *bufs[2] = { g_dma_buf, g_dma_buf + half_px };
    int chunk_lines = half_px / w;
    if (chunk_lines < 1) chunk_lines = 1;
    if (chunk_lines > h) chunk_lines = h;

    spi_transaction_t trans[2];
    int cur = 0;
    bool in_flight = false;

    for (int row = 0; row < h; row += chunk_lines) {
        int lines = (h - row < chunk_lines) ? (h - row) : chunk_lines;
        uint16_t *dst = bufs[cur];
        for (int ly = 0; ly < lines; ly++) {
            const uint16_t *src = &g_fb[(y0 + row + ly) * DISP_W + x0];
            int i = 0;
            if ((((uintptr_t)src | (uintptr_t)dst) & 3) == 0) {
                const uint32_t *s32 = (const uint32_t *)src;
                uint32_t *d32 = (uint32_t *)dst;
                int pairs = w >> 1;
                for (int p = 0; p < pairs; p++) {
                    uint32_t v = s32[p];
                    d32[p] = ((v & 0x00FF00FFu) << 8) | ((v & 0xFF00FF00u) >> 8);
                }
                i = pairs << 1;
            }
            for (; i < w; i++) {
                dst[i] = __builtin_bswap16(src[i]);
            }
            dst += w;
        }

        if (in_flight) {
            spi_transaction_t *done = NULL;
            spi_device_get_trans_result(spi, &done, portMAX_DELAY);
            in_flight = false;
        }

        memset(&trans[cur], 0, sizeof(trans[cur]));
        trans[cur].length = (size_t)lines * (size_t)w * 16;
        trans[cur].tx_buffer = bufs[cur];
        gpio_set_level(PIN_NUM_DC, 1);
        spi_device_queue_trans(spi, &trans[cur], portMAX_DELAY);
        in_flight = true;
        cur ^= 1;
    }

    if (in_flight) {
        spi_transaction_t *done = NULL;
        spi_device_get_trans_result(spi, &done, portMAX_DELAY);
    }
}

void js_display_hw_flush(void)
{
    js_display_hw_flush_rect(0, 0, DISP_W, DISP_H);
}

static inline void fb_set_pixel(int x, int y, uint16_t color)
{
    if (x < 0 || y < 0 || x >= DISP_W || y >= DISP_H) return;
    g_fb[y * DISP_W + x] = color;
}

uint16_t *js_display_framebuffer(void) { return g_fb; }
int js_display_width(void)  { return DISP_W; }
int js_display_height(void) { return DISP_H; }

/* ------------------------------------------------------------------ */
/* SPI bus handover — used by js_sd.c while the microSD owns SPI2.     */
/* The Fire's LCD and SD slot share SCK/MOSI (18/23); only one driver  */
/* can own the bus at a time.                                          */
/* ------------------------------------------------------------------ */

void js_display_bus_release(void)
{
    if (!s_bus_active) return;
    if (spi) {
        spi_bus_remove_device(spi);
        spi = NULL;
    }
    spi_bus_free(SPI_HOST);
    s_bus_active = false;
    ESP_LOGW(TAG, "SPI bus released (SD handover) — display paused");
}

void js_display_bus_reinit(void)
{
    if (s_bus_active) return;
    if (!init_spi()) {
        ESP_LOGE(TAG, "display bus re-init FAILED — display stays paused");
        return;
    }
    s_bus_active = true;
    ESP_LOGI(TAG, "SPI bus restored — display resumed");
}

bool js_display_bus_is_active(void)
{
    return s_bus_active;
}

/* ---- JS drawing bindings (draw into the framebuffer) ---- */

/* display.clear([color]) */
static JSValue js_display_clear(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    uint32_t color = 0;
    if (argc >= 1) JS_ToInt32(ctx, (int *)&color, argv[0]);
    if (g_fb) {
        for (int i = 0; i < DISP_W * DISP_H; i++) g_fb[i] = (uint16_t)color;
    }
    return JS_UNDEFINED;
}

/* display.fillRect(x, y, w, h, color) */
static JSValue js_display_fill_rect(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int x, y, w, h;
    uint32_t color = 0;
    if (argc < 5 ||
        JS_ToInt32(ctx, &x, argv[0]) || JS_ToInt32(ctx, &y, argv[1]) ||
        JS_ToInt32(ctx, &w, argv[2]) || JS_ToInt32(ctx, &h, argv[3]) ||
        JS_ToInt32(ctx, (int *)&color, argv[4]))
        return JS_ThrowTypeError(ctx, "fillRect(x, y, w, h, color)");
    if (!g_fb) return JS_UNDEFINED;
    for (int py = y; py < y + h; py++)
        for (int px = x; px < x + w; px++)
            fb_set_pixel(px, py, (uint16_t)color);
    return JS_UNDEFINED;
}

/* display.fillCircle(cx, cy, r, color) */
static JSValue js_display_fill_circle(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int cx, cy, r;
    uint32_t color = 0;
    if (argc < 4 ||
        JS_ToInt32(ctx, &cx, argv[0]) || JS_ToInt32(ctx, &cy, argv[1]) ||
        JS_ToInt32(ctx, &r, argv[2]) || JS_ToInt32(ctx, (int *)&color, argv[3]))
        return JS_ThrowTypeError(ctx, "fillCircle(cx, cy, r, color)");
    if (!g_fb) return JS_UNDEFINED;
    for (int dy = -r; dy <= r; dy++) {
        int span = (int)sqrtf((float)(r * r - dy * dy));
        for (int dx = -span; dx <= span; dx++)
            fb_set_pixel(cx + dx, cy + dy, (uint16_t)color);
    }
    return JS_UNDEFINED;
}

/* display.setPixel(x, y, color) */
static JSValue js_display_set_pixel(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int x, y;
    uint32_t color = 0;
    if (argc < 3 ||
        JS_ToInt32(ctx, &x, argv[0]) || JS_ToInt32(ctx, &y, argv[1]) ||
        JS_ToInt32(ctx, (int *)&color, argv[2]))
        return JS_ThrowTypeError(ctx, "setPixel(x, y, color)");
    if (g_fb) fb_set_pixel(x, y, (uint16_t)color);
    return JS_UNDEFINED;
}

/* display.drawLine(x0, y0, x1, y1, color) — Bresenham */
static JSValue js_display_draw_line(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int x0, y0, x1, y1;
    uint32_t color = 0;
    if (argc < 5 ||
        JS_ToInt32(ctx, &x0, argv[0]) || JS_ToInt32(ctx, &y0, argv[1]) ||
        JS_ToInt32(ctx, &x1, argv[2]) || JS_ToInt32(ctx, &y1, argv[3]) ||
        JS_ToInt32(ctx, (int *)&color, argv[4]))
        return JS_ThrowTypeError(ctx, "drawLine(x0, y0, x1, y1, color)");
    if (!g_fb) return JS_UNDEFINED;

    int dx = (x1 > x0) ? x1 - x0 : x0 - x1;
    int dy = (y1 > y0) ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    uint16_t c = (uint16_t)color;

    while (1) {
        fb_set_pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
    return JS_UNDEFINED;
}

/* display.drawCircle(cx, cy, r, color) — Bresenham outline */
static JSValue js_display_draw_circle(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int cx, cy, r;
    uint32_t color = 0;
    if (argc < 4 ||
        JS_ToInt32(ctx, &cx, argv[0]) || JS_ToInt32(ctx, &cy, argv[1]) ||
        JS_ToInt32(ctx, &r, argv[2]) || JS_ToInt32(ctx, (int *)&color, argv[3]))
        return JS_ThrowTypeError(ctx, "drawCircle(cx, cy, r, color)");
    if (!g_fb) return JS_UNDEFINED;

    int x = r, y = 0, err = 0;
    uint16_t c = (uint16_t)color;
    while (x >= y) {
        fb_set_pixel(cx + x, cy + y, c);
        fb_set_pixel(cx + y, cy + x, c);
        fb_set_pixel(cx - y, cy + x, c);
        fb_set_pixel(cx - x, cy + y, c);
        fb_set_pixel(cx - x, cy - y, c);
        fb_set_pixel(cx - y, cy - x, c);
        fb_set_pixel(cx + y, cy - x, c);
        fb_set_pixel(cx + x, cy - y, c);
        if (err <= 0) { y += 1; err += 2 * y + 1; }
        if (err > 0)  { x -= 1; err -= 2 * x + 1; }
    }
    return JS_UNDEFINED;
}

/* display.setText(x, y, text, color) — 5x7 font @ text-size scale */
static int g_text_scale = 2;   /* default 2x for readability on the 2" panel */

static JSValue js_display_set_text_size(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int s;
    if (argc < 1 || JS_ToInt32(ctx, &s, argv[0]) || s < 1 || s > 8)
        return JS_ThrowTypeError(ctx, "display.setTextSize(1..8)");
    g_text_scale = s;
    return JS_UNDEFINED;
}

static JSValue js_display_set_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int x, y;
    uint32_t color = 0xFFFF;
    if (argc < 4 ||
        JS_ToInt32(ctx, &x, argv[0]) || JS_ToInt32(ctx, &y, argv[1]) ||
        JS_ToInt32(ctx, (int *)&color, argv[3]))
        return JS_ThrowTypeError(ctx, "setText(x, y, text, color)");
    const char *text = JS_ToCString(ctx, argv[2]);
    if (!text) return JS_EXCEPTION;
    if (!g_fb) { JS_FreeCString(ctx, text); return JS_UNDEFINED; }

    const int scale = g_text_scale;
    const int glyph_w = 5 * scale;
    const int glyph_h = 7 * scale;
    const int advance = 6 * scale - 1;
    int32_t cursor_x = x;
    uint16_t c = (uint16_t)color;

    for (const char *p = text; *p; p++) {
        uint8_t ch = (uint8_t)*p;
        if (ch == '\n') { cursor_x = x; y += glyph_h + 1; continue; }
        if (ch == '\r') continue;
        if (ch < 0x20 || ch > 0x7E) continue;
        if (cursor_x + glyph_w > DISP_W || y + glyph_h > DISP_H) break;

        uint8_t glyph = ch - 0x20;
        for (int col = 0; col < 5; col++) {
            uint8_t bits = font_5x7[glyph][col];
            for (int row = 0; row < 7; row++) {
                if (bits & (1u << row)) {
                    for (int sx = 0; sx < scale; sx++) {
                        for (int sy = 0; sy < scale; sy++) {
                            fb_set_pixel(cursor_x + col * scale + sx,
                                         y + row * scale + sy, c);
                        }
                    }
                }
            }
        }
        cursor_x += advance;
    }

    JS_FreeCString(ctx, text);
    return JS_UNDEFINED;
}

/* Helper: extract raw bytes from TypedArray or ArrayBuffer */
static uint8_t *get_buf_ptr(JSContext *ctx, JSValueConst val, size_t *out_len)
{
    size_t off = 0, len = 0, bpe = 0;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, val, &off, &len, &bpe);
    if (!JS_IsException(ab)) {
        size_t total = 0;
        uint8_t *p = JS_GetArrayBuffer(ctx, &total, ab);
        JS_FreeValue(ctx, ab);
        if (!p || off + len > total) return NULL;
        *out_len = len;
        return p + off;
    }
    JS_FreeValue(ctx, JS_GetException(ctx));
    return JS_GetArrayBuffer(ctx, out_len, val);
}

/* display.blitIndexed(x, y, w, h, scale, indicesUint8, paletteUint16) */
static JSValue js_display_blit_indexed(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!display_ready || !g_fb || argc < 7) return JS_UNDEFINED;
    int32_t ox = 0, oy = 0, w = 0, h = 0, scale = 1;
    JS_ToInt32(ctx, &ox, argv[0]);
    JS_ToInt32(ctx, &oy, argv[1]);
    JS_ToInt32(ctx, &w, argv[2]);
    JS_ToInt32(ctx, &h, argv[3]);
    JS_ToInt32(ctx, &scale, argv[4]);
    if (w <= 0 || h <= 0 || scale <= 0) return JS_UNDEFINED;

    size_t idx_len = 0, pal_bytes = 0;
    const uint8_t *idx = get_buf_ptr(ctx, argv[5], &idx_len);
    const uint16_t *pal = (const uint16_t *)get_buf_ptr(ctx, argv[6], &pal_bytes);
    if (!idx || !pal || idx_len < (size_t)w * (size_t)h || pal_bytes < 2) {
        return JS_ThrowTypeError(ctx, "blitIndexed: invalid buffer/palette");
    }
    size_t pal_len = pal_bytes >> 1;

    if (scale == 1 && ox == 0 && oy == 0 && w == DISP_W && h == DISP_H) {
        for (int i = 0; i < DISP_W * DISP_H; i++) {
            uint8_t c = idx[i];
            g_fb[i] = pal[c < pal_len ? c : pal_len - 1];
        }
        return JS_UNDEFINED;
    }

    for (int sy = 0; sy < h; sy++) {
        int dy0 = oy + sy * scale;
        if (dy0 >= DISP_H) break;
        if (dy0 + scale <= 0) continue;
        const uint8_t *row = idx + sy * w;
        for (int sx = 0; sx < w; sx++) {
            int dx0 = ox + sx * scale;
            if (dx0 >= DISP_W) break;
            if (dx0 + scale <= 0) continue;
            uint8_t c = row[sx];
            uint16_t col = pal[c < pal_len ? c : pal_len - 1];
            int y_end = dy0 + scale; if (y_end > DISP_H) y_end = DISP_H;
            int x_end = dx0 + scale; if (x_end > DISP_W) x_end = DISP_W;
            int y_beg = dy0 < 0 ? 0 : dy0;
            int x_beg = dx0 < 0 ? 0 : dx0;
            for (int yy = y_beg; yy < y_end; yy++) {
                uint16_t *dst = &g_fb[yy * DISP_W + x_beg];
                for (int xx = x_beg; xx < x_end; xx++) *dst++ = col;
            }
        }
    }
    return JS_UNDEFINED;
}

void js_display_init(JSContext *ctx)
{
    /* Register display functions with QuickJS */
    JSValue display_obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry display_funcs[] = {
        JS_CFUNC_DEF("clear",         0, js_display_clear),
        JS_CFUNC_DEF("fillRect",      5, js_display_fill_rect),
        JS_CFUNC_DEF("fillRectangle", 5, js_display_fill_rect),
        JS_CFUNC_DEF("fillCircle",    4, js_display_fill_circle),
        JS_CFUNC_DEF("setPixel",      3, js_display_set_pixel),
        JS_CFUNC_DEF("drawLine",      5, js_display_draw_line),
        JS_CFUNC_DEF("drawCircle",    4, js_display_draw_circle),
        JS_CFUNC_DEF("setText",       4, js_display_set_text),
        JS_CFUNC_DEF("setTextSize",   1, js_display_set_text_size),
        JS_CFUNC_DEF("drawImage",     6, js_display_draw_image),
        JS_CFUNC_DEF("blitIndexed",   7, js_display_blit_indexed),
        JS_CFUNC_DEF("flush",         0, js_display_flush),
        JS_CFUNC_DEF("flushRect",     4, js_display_flush_rect),
    };
    JS_SetPropertyFunctionList(ctx, display_obj, display_funcs, countof(display_funcs));

    /* Add properties for display dimensions */
    JS_SetPropertyStr(ctx, display_obj, "width",  JS_NewInt32(ctx, DISP_W));
    JS_SetPropertyStr(ctx, display_obj, "height", JS_NewInt32(ctx, DISP_H));

    /* Common RGB565 color constants */
    JS_SetPropertyStr(ctx, display_obj, "BLACK",  JS_NewInt32(ctx, 0x0000));
    JS_SetPropertyStr(ctx, display_obj, "WHITE",  JS_NewInt32(ctx, 0xFFFF));
    JS_SetPropertyStr(ctx, display_obj, "RED",    JS_NewInt32(ctx, 0xF800));
    JS_SetPropertyStr(ctx, display_obj, "GREEN",  JS_NewInt32(ctx, 0x07E0));
    JS_SetPropertyStr(ctx, display_obj, "BLUE",   JS_NewInt32(ctx, 0x001F));
    JS_SetPropertyStr(ctx, display_obj, "YELLOW", JS_NewInt32(ctx, 0xFFE0));
    JS_SetPropertyStr(ctx, display_obj, "CYAN",   JS_NewInt32(ctx, 0x07FF));

    /* Expose to global context */
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "display", display_obj);
    JS_FreeValue(ctx, global);
}

JSValue js_display_flush(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    js_display_hw_flush();
    return JS_UNDEFINED;
}

static JSValue js_display_flush_rect(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int32_t x = 0, y = 0, w = DISP_W, h = DISP_H;
    if (argc < 4 ||
        JS_ToInt32(ctx, &x, argv[0]) || JS_ToInt32(ctx, &y, argv[1]) ||
        JS_ToInt32(ctx, &w, argv[2]) || JS_ToInt32(ctx, &h, argv[3])) {
        return JS_ThrowTypeError(ctx, "display.flushRect(x, y, w, h)");
    }
    js_display_hw_flush_rect(x, y, w, h);
    return JS_UNDEFINED;
}
