/* Default scrolling engine: rest at the start, scroll left at constant speed, rest again when the text wraps.
 * Replace the body of lcd_scroll_offset() to change how it moves; see lcd_scroll.h for the contract. */
#include "lcd_scroll.h"

#define PAUSE_MS 2000u /* the text rests at the start of every pass so the beginning can be read */

unsigned lcd_scroll_offset(const lcd_scroll_params_t *p, uint32_t elapsed_ms) {
    if (!p || p->text_px <= p->view_px || p->speed_px_s == 0) return 0;
    const unsigned cycle = p->text_px + p->gap_px;
    const uint32_t move_ms = (uint32_t)((uint64_t)cycle * 1000u / p->speed_px_s);
    const uint32_t phase = elapsed_ms % (PAUSE_MS + move_ms);
    if (phase < PAUSE_MS) return 0;
    return (unsigned)((uint64_t)(phase - PAUSE_MS) * p->speed_px_s / 1000u) % cycle;
}
