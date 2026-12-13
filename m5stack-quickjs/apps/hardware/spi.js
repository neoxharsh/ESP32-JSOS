// spi.js — SPI master status / usage reference
// The Fire exposes few free GPIOs (display owns SPI2 on 14/18/23/27/32/33,
// I2C on 21/22, speaker 25, mic 34, LED bar 15, buttons 37-39, TF card on
// 4/19 sharing the display bus, and 16/17 are PSRAM — never use those).
// Wire an external device to free GPIOs and call spi.setup() as shown.

function loop() {
    display.clear(0x0000);
    display.setText(10, 8, "SPI master (default: VSPI)", 0x07FF);
    display.drawLine(8, 24, 312, 24, 0x07FF);

    display.setText(10, 38, "Module is ready. Example:", 0xFFFF);
    display.setText(10, 62, "spi.setup({mosi:26, miso:36,", 0x07E0);
    display.setText(10, 80, "  sclk:GpioX, cs:GpioY,", 0x07E0);
    display.setText(10, 98, "  hz:1000000, mode:0});", 0x07E0);
    display.setText(10, 122, "var rx = spi.transfer([1,2,3]);", 0x07E0);
    display.setText(10, 140, "spi.write([0xAB, 0xCD]);", 0x07E0);
    display.setText(10, 158, "spi.close();", 0x07E0);

    display.setText(10, 184, "Avoid pins: 15,16,17,18,21,", 0xFFE0);
    display.setText(10, 200, "22,23,25,27,32,33,34,37-39", 0xFFE0);
    display.flush();
}

m5stack.setLoop(loop);
console.log("spi demo started");
