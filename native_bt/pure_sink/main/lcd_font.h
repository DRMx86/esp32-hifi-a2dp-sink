#ifndef PURE_SINK_LCD_FONT_H
#define PURE_SINK_LCD_FONT_H
/* ProFont (the font of the u8g2 sketch) in three sizes, as pixel columns. Generated: tools/gen_lcd_font.py. */
#include <stdint.h>

#define LCD_GLYPH_COUNT 98u /* ASCII 0x20..0x7e, then the play, pause and stop icons */

enum { LCD_FACE_17, LCD_FACE_22, LCD_FACE_29, LCD_FACE_COUNT }; /* profont17 (9x17), profont22 (12x22), profont29 (16x29) */

typedef struct {
    uint8_t w, h;          /* cell size in pixels (the font is monospaced) */
    const uint32_t *cols;  /* [glyph * w + column], bit r = row r (0 = top) */
} lcd_face_t;

extern const lcd_face_t lcd_faces[LCD_FACE_COUNT];
#endif
