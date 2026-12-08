#ifndef PURE_SINK_BOARD_PINS_H
#define PURE_SINK_BOARD_PINS_H
/* Every GPIO this firmware uses, in one place, for the ideaspark ESP32 1.9" TFT LCD board (ST7789, 170x320).
 * The LCD wiring is fixed by the board (see its pinout card); the rest is wiring you do yourself:
 *
 *   PCM5102A  BCK -> GPIO25   DIN -> GPIO26   LCK (LRCK/WS) -> GPIO27   (three neighbours on the left header,
 *                                                                        in the same order as on the module)
 *             VIN -> 3V3 (or VIN/5V if your module has a regulator)   GND -> GND   SCK -> GND
 *   Status LED (optional)  GPIO22, active low (3V3 -> R -> LED -> GPIO22)
 *   BOOT button            GPIO0 (on the board)
 *   Brightness button      GPIO33 -> push button -> GND (internal pull-up; each press steps the backlight level)
 *   Previous / Play-pause / Next buttons   GPIO12 / GPIO13 / GPIO14 -> push button -> GND (internal pull-up)
 *
 * Pins left alone on purpose: GPIO6..11 (flash), GPIO34..39 (input only), GPIO1/GPIO3 (console UART0), GPIO5, 16, 17,
 * 19, 21 (free for later). GPIO2 and GPIO15 are strapping pins, but the board's own LCD wiring uses them.
 * GPIO12 is the flash-voltage strapping pin (MTDI): it is only safe for the Previous button because the button pulls
 * it to GND (the 3.3 V setting every 3.3 V flash module expects) and nothing pulls it high. Do not add an external
 * pull-up to it, and do not hold the Previous button while powering on a module with 1.8 V flash. */
#include <stdint.h>

/* PCM5102A, I2S (no MCLK) */
#define PIN_I2S_BCK 25
#define PIN_I2S_DIN 26
#define PIN_I2S_LRCK 27

/* LCD (ST7789 on SPI3/VSPI: MOSI and SCLK are VSPI's native pins, CS/DC/RST/BLK are plain GPIOs) */
#define PIN_LCD_MOSI 23
#define PIN_LCD_SCLK 18
#define PIN_LCD_CS 15
#define PIN_LCD_DC 2
#define PIN_LCD_RST 4
#define PIN_LCD_BLK 32

#define PIN_STATUS_LED 22
#define PIN_BOOT_BUTTON 0
#define PIN_DIM_BUTTON 33 /* push button to GND: display brightness (was GPIO13 before the media buttons) */
#define PIN_KEY_PREV 12   /* push button to GND: previous track */
#define PIN_KEY_PLAY 13   /* push button to GND: play / pause */
#define PIN_KEY_NEXT 14   /* push button to GND: next track */
#define PIN_CONSOLE_TX 1
#define PIN_CONSOLE_RX 3

#define PIN_BIT(p) (1ULL << (p))
#define BOARD_PIN_MASK                                                                                           \
    (PIN_BIT(PIN_I2S_BCK) | PIN_BIT(PIN_I2S_DIN) | PIN_BIT(PIN_I2S_LRCK) | PIN_BIT(PIN_LCD_MOSI) |               \
     PIN_BIT(PIN_LCD_SCLK) | PIN_BIT(PIN_LCD_CS) | PIN_BIT(PIN_LCD_DC) | PIN_BIT(PIN_LCD_RST) |                 \
     PIN_BIT(PIN_LCD_BLK) | PIN_BIT(PIN_STATUS_LED) | PIN_BIT(PIN_BOOT_BUTTON) | PIN_BIT(PIN_DIM_BUTTON) | PIN_BIT(PIN_KEY_PREV) |         \
     PIN_BIT(PIN_KEY_PLAY) | PIN_BIT(PIN_KEY_NEXT) | PIN_BIT(PIN_CONSOLE_TX) | PIN_BIT(PIN_CONSOLE_RX))
#define BOARD_PIN_COUNT 17

/* A pin used twice would set one bit twice and leave fewer bits than pins. */
_Static_assert(__builtin_popcountll(BOARD_PIN_MASK) == BOARD_PIN_COUNT, "GPIO conflict: two functions share a pin");
/* No flash pins (6..11), no input-only pins (34..39) used as outputs. */
_Static_assert((BOARD_PIN_MASK & (0x1fULL << 6)) == 0, "GPIO6..11 are the flash pins");
_Static_assert((BOARD_PIN_MASK & (0x3fULL << 34)) == 0, "GPIO34..39 are input only");
#endif
