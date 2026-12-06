#ifndef PURE_SINK_LCD_DISPLAY_H
#define PURE_SINK_LCD_DISPLAY_H
/* ST7789 LCD of the ideaspark ESP32 1.9" TFT board (170x320, used landscape as 320x170) showing the phone's AVRCP
 * metadata (title, artist, album), codec, sample format, play state and volume.
 *
 * The host owner (app_main) is the only code that reads Bluetooth/stream state; it hands a small copy to
 * lcd_display_publish(). A low-priority task on core 0 (the decoder core, away from the Bluetooth core) renders
 * it and sends only the bands that changed over SPI (a few KB at a time), so the display never calls into
 * the stack and a slow panel cannot stall audio.
 *
 * Pins are fixed by the board, see board_pins.h. Options (override with -D in main/CMakeLists.txt): */
#include <stdbool.h>

#include "board_pins.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lcd_render.h"

#ifndef LCD_SPI_HZ
#define LCD_SPI_HZ 40000000 /* ST7789 accepts up to ~62 MHz writes; lower it if a long wire shows noise */
#endif
#ifndef LCD_FLIP
#define LCD_FLIP 0 /* 1 rotates the picture by 180 degrees (USB connector on the other side) */
#endif
#ifndef LCD_INVERT
#define LCD_INVERT 1 /* the ideaspark IPS panel needs display inversion on; 0 if colors look negative */
#endif
#ifndef LCD_BGR
#define LCD_BGR 0 /* 1 if red and blue are swapped */
#endif
#ifndef LCD_Y_OFFSET
#define LCD_Y_OFFSET 35 /* the 170-pixel side sits at 35..204 of the controller's 240-pixel RAM */
#endif
#ifndef LCD_IDLE_OFF_MS
#define LCD_IDLE_OFF_MS 300000u /* backlight off after this long without a phone; 0 = never */
#endif
#ifndef LCD_BRIGHTNESS_PCT_1
#define LCD_BRIGHTNESS_PCT_1 100u /* the BOOT button steps through these backlight levels (1.5-3 s hold) */
#endif
#ifndef LCD_BRIGHTNESS_PCT_2
#define LCD_BRIGHTNESS_PCT_2 45u
#endif
#ifndef LCD_BRIGHTNESS_PCT_3
#define LCD_BRIGHTNESS_PCT_3 12u
#endif
#define LCD_TASK_PRIORITY 1 /* below the decoder (19): the display only uses spare time */
#define LCD_TASK_CORE 0
#define LCD_TASK_STACK 4096u

/* Create the display task. Returns false only if the task could not be created. Call once, early, after the PCM
 * ring has been allocated. */
bool lcd_display_init(const char *device_name);
/* Any task, nonblocking (a few microseconds): copy the new state for the display task and wake it. */
void lcd_display_publish(const lcd_info_t *info);
/* Any task: next backlight level (wraps around). */
void lcd_display_cycle_brightness(void);
/* For stack-usage logging. NULL before init. */
TaskHandle_t lcd_display_task(void);
#endif
