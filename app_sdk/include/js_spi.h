/*
 * M5Stack QuickJS OS — Generic SPI master (js_spi)
 *
 * One active bus + device at a time (re-run spi.setup() to switch).
 * The Fire's display owns SPI2_HOST, so the default host here is
 * SPI3_HOST (VSPI). NOTE: GPIO16/17 are tied to PSRAM on the Fire —
 * never use them for SPI.
 *
 *   spi.setup({mosi, miso, sclk, cs, hz?, mode?, host?})
 *       host: 2 = SPI2_HOST (HSPI, used by the display — avoid),
 *             3 = SPI3_HOST (VSPI, default)
 *       mode: SPI mode 0..3 (default 0), hz: clock (default 1 MHz)
 *   spi.transfer(txArray, rxLen?)  full-duplex; returns received bytes
 *                                  (rxLen defaults to tx length)
 *   spi.write(txArray)             write-only transaction
 *   spi.close()
 */

#ifndef JS_SPI_H
#define JS_SPI_H

#include "quickjs.h"

void js_spi_init(JSContext *ctx);

#endif /* JS_SPI_H */
