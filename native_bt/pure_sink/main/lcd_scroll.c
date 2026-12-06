/* The scrolling engine: see lcd_scroll.h. Replace lcd_scroll_step() to change how text moves. */
#include "lcd_scroll.h"

enum { PHASE_START_PAUSE = 0, PHASE_MOVING, PHASE_END_PAUSE };

void lcd_scroll_reset(lcd_scroll_t *s, uint32_t now_ms) {
    s->line = 0;
    s->phase = PHASE_START_PAUSE;
    s->since_ms = now_ms;
}

void lcd_scroll_step(lcd_scroll_t *s, uint32_t now_ms, const unsigned overflow_px[LCD_SCROLL_LINES],
                     unsigned offset_px[LCD_SCROLL_LINES]) {
    for (unsigned i = 0; i < LCD_SCROLL_LINES; ++i) offset_px[i] = 0;

    /* Lines that fit are skipped at once; the next line's start pause begins now. */
    for (unsigned tried = 0; overflow_px[s->line] == 0; ++tried) {
        s->line = (uint8_t)((s->line + 1u) % LCD_SCROLL_LINES);
        s->phase = PHASE_START_PAUSE;
        s->since_ms = now_ms;
        if (tried + 1u >= LCD_SCROLL_LINES) return; /* nothing overflows: nothing moves */
    }
    const unsigned overflow = overflow_px[s->line];

    if (s->phase == PHASE_START_PAUSE) {
        if (now_ms - s->since_ms < LCD_SCROLL_START_PAUSE_MS) return;
        s->phase = PHASE_MOVING;
        s->since_ms = now_ms;
    }
    if (s->phase == PHASE_MOVING) {
        const uint32_t steps = (now_ms - s->since_ms) / LCD_SCROLL_STEP_MS;
        const uint64_t moved = (uint64_t)steps * LCD_SCROLL_STEP_PX;
        if (moved < overflow) {
            offset_px[s->line] = (unsigned)moved;
            return;
        }
        s->phase = PHASE_END_PAUSE; /* the end of the text is in view */
        s->since_ms = now_ms;
    }
    offset_px[s->line] = overflow;
    if (now_ms - s->since_ms >= LCD_SCROLL_END_PAUSE_MS) {
        offset_px[s->line] = 0; /* jump back to the start and pass the turn on */
        s->line = (uint8_t)((s->line + 1u) % LCD_SCROLL_LINES);
        s->phase = PHASE_START_PAUSE;
        s->since_ms = now_ms;
    }
}
