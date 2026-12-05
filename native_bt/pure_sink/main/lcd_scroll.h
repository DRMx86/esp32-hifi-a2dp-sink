#ifndef PURE_SINK_LCD_SCROLL_H
#define PURE_SINK_LCD_SCROLL_H
/* Scrolling engine for text that is wider than its box.
 *
 * This is the one place that decides how a marquee moves, so it can be swapped for a smoother implementation
 * without touching the renderer: lcd_render.c only calls lcd_scroll_offset() once per frame per line and draws the
 * line shifted left by the returned number of pixels (wrapping around after text_px + gap_px).
 * Pure C, no ESP-IDF dependency (host-testable). */
#include <stdint.h>

typedef struct {
    unsigned text_px;  /* width of the whole text, in pixels */
    unsigned view_px;  /* width of the box it scrolls in */
    unsigned gap_px;   /* blank space between the end of the text and its restart */
    unsigned speed_px_s; /* wanted speed, pixels per second */
} lcd_scroll_params_t;

/* Offset in pixels (0 .. text_px + gap_px - 1) of the text's left edge, 'elapsed_ms' after the text first appeared.
 * Returns 0 for text that fits. Called every frame, must be cheap and must not block. */
unsigned lcd_scroll_offset(const lcd_scroll_params_t *p, uint32_t elapsed_ms);

/* Redraw interval wanted while any line scrolls. */
#define LCD_SCROLL_FRAME_MS 16u
#endif
