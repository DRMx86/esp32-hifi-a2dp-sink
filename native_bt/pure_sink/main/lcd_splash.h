#ifndef PURE_SINK_LCD_SPLASH_H
#define PURE_SINK_LCD_SPLASH_H
/* Boot splash: a skull, 1 bit per pixel, XBM layout (LSB = leftmost pixel, rows padded to whole bytes). */
#include <stdint.h>

#define LCD_SPLASH_W 48u
#define LCD_SPLASH_H 41u
extern const uint8_t lcd_splash_bits[((LCD_SPLASH_W + 7u) / 8u) * LCD_SPLASH_H];
#endif
