#ifndef PURE_SINK_LCD_SCROLL_H
#define PURE_SINK_LCD_SCROLL_H
/* Scrolling engine, ported from the OLED_ESP32S3_PICOW sketch. The behavior is the sketch's:
 *
 *   - The three lines (artist, title, album) take turns; only the line whose turn it is moves.
 *   - A line that fits is skipped at once. If nothing overflows, nothing moves.
 *   - The turn of an overflowing line: rest at the start for LCD_SCROLL_START_PAUSE_MS, move left by
 *     LCD_SCROLL_STEP_PX every LCD_SCROLL_STEP_MS until the end of the text is visible, rest there for
 *     LCD_SCROLL_END_PAUSE_MS, jump back to the start, and pass the turn to the next line.
 *
 * This is the one place that decides how text moves; lcd_render.c only gives it how far each line overflows
 * its box and draws every line shifted left by the returned offset. Pure C, no ESP-IDF dependency. */
#include <stdint.h>

#ifndef LCD_SCROLL_START_PAUSE_MS
#define LCD_SCROLL_START_PAUSE_MS 3000u /* SCROLL_START_PAUSE */
#endif
#ifndef LCD_SCROLL_END_PAUSE_MS
#define LCD_SCROLL_END_PAUSE_MS 1500u /* SCROLL_END_PAUSE */
#endif
#ifndef LCD_SCROLL_STEP_MS
#define LCD_SCROLL_STEP_MS 15u /* SCROLL_SPEED: one step per 15 ms */
#endif
#ifndef LCD_SCROLL_STEP_PX
#define LCD_SCROLL_STEP_PX 1u /* pixels per step; 2 doubles the speed */
#endif
/* Redraw interval wanted while any line overflows. */
#define LCD_SCROLL_FRAME_MS 16u

#define LCD_SCROLL_LINES 3u

typedef struct {
    uint8_t line;     /* whose turn it is */
    uint8_t phase;    /* start pause, moving, end pause */
    uint32_t since_ms; /* when the phase began */
} lcd_scroll_t;

/* Start over with the first line's turn (the text changed). */
void lcd_scroll_reset(lcd_scroll_t *s, uint32_t now_ms);

/* Advance to now_ms. overflow_px[i] = how many pixels line i is wider than its box (0 if it fits). Writes every
 * line's current offset (pixels shifted left; 0 .. overflow_px[i]) to offset_px. Call it every frame; cheap, never
 * blocks. */
void lcd_scroll_step(lcd_scroll_t *s, uint32_t now_ms, const unsigned overflow_px[LCD_SCROLL_LINES],
                     unsigned offset_px[LCD_SCROLL_LINES]);
#endif
