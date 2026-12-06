/* LCD text rendering and screen layout: see lcd_render.h. No ESP-IDF includes on purpose (host-testable). */
#include "lcd_render.h"

#include <stdio.h>
#include <string.h>

#include "lcd_scroll.h"

#define CELL 6u            /* 5 pixel columns + 1 gap */
#define ICON_PLAY 95u
#define ICON_PAUSE 96u
#define ICON_STOP 97u
#define GLYPH_COUNT 98u
#define GLYPH_SPACE 0u
#define GLYPH_QUESTION ('?' - 0x20)

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xf8u) << 8) | (((g) & 0xfcu) << 3) | ((unsigned)(b) >> 3)))
#define COLOR_BG RGB565(0, 0, 0)
#define COLOR_TITLE RGB565(255, 255, 255)
#define COLOR_ARTIST RGB565(205, 210, 222)
#define COLOR_ALBUM RGB565(128, 134, 148)
#define COLOR_CODEC RGB565(255, 255, 255)
#define COLOR_VOLUME RGB565(255, 255, 255)
#define COLOR_BAR_OK RGB565(144, 238, 144)  /* light green */
#define COLOR_BAR_HIGH RGB565(255, 64, 64)  /* red */
#define COLOR_DIM RGB565(140, 146, 160)
#define COLOR_TRACK RGB565(48, 52, 60)

/* 5x7 glyphs, one byte per row, bit 4 = leftmost pixel. Index = ASCII code - 0x20, then play/pause/stop icons. */
static const uint8_t font_rows[GLYPH_COUNT][7] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}, /* ! */
    {0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00}, /* " */
    {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}, /* # */
    {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}, /* $ */
    {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}, /* % */
    {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}, /* & */
    {0x0C, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}, /* ' */
    {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}, /* ( */
    {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}, /* ) */
    {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}, /* * */
    {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}, /* + */
    {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}, /* , */
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}, /* - */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}, /* . */
    {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}, /* / */
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, /* 0 */
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, /* 1 */
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, /* 2 */
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}, /* 3 */
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, /* 4 */
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, /* 5 */
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, /* 6 */
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, /* 7 */
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, /* 8 */
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, /* 9 */
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}, /* : */
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08}, /* ; */
    {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}, /* < */
    {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}, /* = */
    {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}, /* > */
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}, /* ? */
    {0x0E, 0x11, 0x01, 0x0D, 0x15, 0x15, 0x0E}, /* @ */
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, /* A */
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, /* B */
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, /* C */
    {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}, /* D */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, /* E */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, /* F */
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, /* G */
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, /* H */
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, /* I */
    {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}, /* J */
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, /* K */
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, /* L */
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, /* M */
    {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}, /* N */
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, /* O */
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, /* P */
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, /* Q */
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, /* R */
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, /* S */
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, /* T */
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, /* U */
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}, /* V */
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}, /* W */
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}, /* X */
    {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}, /* Y */
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}, /* Z */
    {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}, /* [ */
    {0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00}, /* \ */
    {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}, /* ] */
    {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}, /* ^ */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}, /* _ */
    {0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00}, /* ` */
    {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}, /* a */
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E}, /* b */
    {0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E}, /* c */
    {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F}, /* d */
    {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}, /* e */
    {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}, /* f */
    {0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E}, /* g */
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}, /* h */
    {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}, /* i */
    {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}, /* j */
    {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}, /* k */
    {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, /* l */
    {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}, /* m */
    {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}, /* n */
    {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}, /* o */
    {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}, /* p */
    {0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01}, /* q */
    {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}, /* r */
    {0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E}, /* s */
    {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}, /* t */
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}, /* u */
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}, /* v */
    {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}, /* w */
    {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}, /* x */
    {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}, /* y */
    {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}, /* z */
    {0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02}, /* { */
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, /* | */
    {0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08}, /* } */
    {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00}, /* ~ */
    {0x10, 0x18, 0x1C, 0x1E, 0x1C, 0x18, 0x10}, /* play icon */
    {0x1B, 0x1B, 0x1B, 0x1B, 0x1B, 0x1B, 0x1B}, /* pause icon */
    {0x00, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x00}, /* stop icon */
};

/* Latin-1 U+00C0..U+00FF folded to the nearest ASCII letter. */
static const char latin1_fold[64 + 1] = "AAAAAAACEEEEIIII"
                                        "DNOOOOOxOUUUUYPs"
                                        "aaaaaaaceeeeiiii"
                                        "dnooooo/ouuuuypy";
_Static_assert(sizeof(latin1_fold) == 64 + 1, "Latin-1 fold table covers U+00C0..U+00FF");
/* ------------------------------------------------------------------ text */
static uint8_t glyph_for(uint32_t cp) {
    if (cp >= 0x20 && cp <= 0x7e) return (uint8_t)(cp - 0x20);
    if (cp >= 0xc0 && cp <= 0xff) return (uint8_t)(latin1_fold[cp - 0xc0] - 0x20);
    switch (cp) {
    case 0x09: case 0xa0: return GLYPH_SPACE;
    case 0x2018: case 0x2019: return (uint8_t)('\'' - 0x20);
    case 0x201c: case 0x201d: return (uint8_t)('"' - 0x20);
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: return (uint8_t)('-' - 0x20);
    case 0x2022: return (uint8_t)('*' - 0x20);
    case 0x2026: return (uint8_t)('.' - 0x20);
    default: return GLYPH_QUESTION;
    }
}

/* Append UTF-8 text as glyphs until the line holds max_n glyphs. Invalid bytes become '?'. */
static void line_append(lcd_line_t *l, const char *text, unsigned max_n) {
    if (max_n > LCD_TEXT_BYTES) max_n = LCD_TEXT_BYTES;
    const uint8_t *p = (const uint8_t *)text;
    while (*p && l->n < max_n) {
        uint8_t a = *p;
        uint32_t cp = 0xfffd;
        unsigned k = 1, used = 1;
        if (a < 0x80) cp = a;
        else if (a >= 0xc2 && a <= 0xdf) { cp = a & 0x1fu; k = 2; }
        else if (a >= 0xe0 && a <= 0xef) { cp = a & 0x0fu; k = 3; }
        else if (a >= 0xf0 && a <= 0xf4) { cp = a & 0x07u; k = 4; }
        if (k > 1) {
            bool ok = true;
            for (unsigned j = 1; j < k; ++j) {
                if ((p[j] & 0xc0u) != 0x80u) { /* also stops at the terminating NUL */
                    ok = false;
                    break;
                }
                cp = (cp << 6) | (p[j] & 0x3fu);
            }
            if (ok) used = k;
            else cp = 0xfffd;
        }
        l->g[l->n++] = glyph_for(cp);
        p += used;
    }
}

static bool line_equal(const lcd_line_t *a, const lcd_line_t *b) {
    return a->n == b->n && memcmp(a->g, b->g, a->n) == 0;
}

/* Width in pixels without the trailing gap column. */
static unsigned text_px(const lcd_line_t *l, unsigned scale) { return l->n ? l->n * CELL * scale - scale : 0u; }

/* Column of glyph g: bit r = row r (bit 0 on top). Column 5 is the gap. */
static uint8_t glyph_column(uint8_t g, unsigned col) {
    if (col >= 5 || g >= GLYPH_COUNT) return 0;
    uint8_t bits = 0;
    for (unsigned r = 0; r < 7; ++r)
        if ((font_rows[g][r] >> (4u - col)) & 1u) bits |= (uint8_t)(1u << r);
    return bits;
}


/* ---------------------------------------------------------------- layout */
typedef struct {
    uint16_t x, y, w, h;
    uint8_t scale, align;
    bool scroll;
    uint16_t fg;
} slot_t;

#define MARGIN 8u
#define CORNER_W 150u
#define CORNER_H 16u /* 7 font rows x 2 + 2 */
static const slot_t slots[LCD_BAND_COUNT] = {
    [LCD_BAND_CODEC] = {MARGIN, 4, CORNER_W, CORNER_H, 2, LCD_ALIGN_LEFT, false, COLOR_CODEC},
    [LCD_BAND_VOLUME] = {LCD_WIDTH - MARGIN - CORNER_W, 4, CORNER_W, CORNER_H, 2, LCD_ALIGN_RIGHT, false, COLOR_VOLUME},
    [LCD_BAND_FORMAT] = {MARGIN, LCD_HEIGHT - 4 - CORNER_H, CORNER_W, CORNER_H, 2, LCD_ALIGN_LEFT, false, COLOR_DIM},
    [LCD_BAND_STATE] = {LCD_WIDTH - MARGIN - CORNER_W, LCD_HEIGHT - 4 - CORNER_H, CORNER_W, CORNER_H, 2, LCD_ALIGN_RIGHT, false,
                        COLOR_DIM},
    [LCD_BAND_TITLE] = {MARGIN, 50, LCD_WIDTH - 2 * MARGIN, 24, 3, LCD_ALIGN_CENTER, true, COLOR_TITLE},
    [LCD_BAND_ARTIST] = {MARGIN, 84, LCD_WIDTH - 2 * MARGIN, 16, 2, LCD_ALIGN_CENTER, true, COLOR_ARTIST},
    [LCD_BAND_ALBUM] = {MARGIN, 106, LCD_WIDTH - 2 * MARGIN, 16, 2, LCD_ALIGN_CENTER, true, COLOR_ALBUM},
    [LCD_BAND_POPUP] = {MARGIN, 60, LCD_WIDTH - 2 * MARGIN, 32, 4, LCD_ALIGN_CENTER, false, COLOR_TITLE},
    [LCD_BAND_POPUP_BAR] = {60, 104, 200, 8, 0, LCD_ALIGN_LEFT, false, COLOR_BAR_OK},
};
/* The scrolling lines take turns in this order (the order of the original sketch). */
static const uint8_t scroll_band[LCD_SCROLL_LINES] = {LCD_BAND_ARTIST, LCD_BAND_TITLE, LCD_BAND_ALBUM};

/* ---------------------------------------------------------------- status */
static void rate_text(char *out, size_t size, uint32_t rate) {
    if (rate % 1000u == 0) snprintf(out, size, "%uk", (unsigned)(rate / 1000u));
    else snprintf(out, size, "%u.%uk", (unsigned)(rate / 1000u), (unsigned)((rate % 1000u) / 100u));
}

static unsigned volume_pct(uint8_t volume) { return ((unsigned)volume * 100u + 63u) / 127u; }

static uint8_t icon_for(const lcd_info_t *i) {
    switch (i->play_status) {
    case 2: return ICON_PAUSE;
    case 0: return ICON_STOP;
    case LCD_PLAY_UNKNOWN: return i->link == LCD_LINK_STREAMING ? ICON_PLAY : ICON_STOP;
    default: return ICON_PLAY; /* playing, seeking */
    }
}

static const char *state_text(const lcd_info_t *i) {
    switch (icon_for(i)) {
    case ICON_PAUSE: return "Paused";
    case ICON_STOP: return "Stopped";
    default: return "Playing";
    }
}

/* ----------------------------------------------------------------- scene */
static void band_reset(lcd_band_t *b, unsigned id) {
    const slot_t *sl = &slots[id];
    memset(b, 0, sizeof(*b));
    b->x = sl->x;
    b->y = sl->y;
    b->w = sl->w;
    b->h = sl->h;
    b->fg = sl->fg;
    b->bg = COLOR_BG;
    b->scale = sl->scale;
    b->align = sl->align;
    b->scroll = sl->scroll;
    b->kind = LCD_BAND_EMPTY;
}

void lcd_scene_init(lcd_scene_t *s, const char *device_name) {
    memset(s, 0, sizeof(*s));
    strncpy(s->name, device_name ? device_name : "", LCD_NAME_CHARS);
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) {
        band_reset(&s->band[i], i);
        s->drawn[i] = s->band[i];
        s->drawn_valid[i] = true; /* the display task clears the whole screen once at start-up */
    }
    lcd_scroll_reset(&s->scroll, 0);
}

static void band_empty(lcd_scene_t *s, unsigned id) {
    lcd_band_t *b = &s->band[id];
    b->kind = LCD_BAND_EMPTY;
    b->line.n = 0;
    b->pct = 0;
    b->offset = 0;
}

/* Show text in a band; the scroll clock restarts whenever the text changes. */
static void band_text(lcd_scene_t *s, unsigned id, const char *text, const uint8_t *icon) {
    lcd_band_t *b = &s->band[id];
    lcd_line_t next;
    memset(&next, 0, sizeof next);
    if (icon) {
        next.g[next.n++] = *icon;
        next.g[next.n++] = GLYPH_SPACE;
    }
    line_append(&next, text, LCD_TEXT_BYTES);
    if (next.n == 0) {
        band_empty(s, id);
        return;
    }
    if (b->kind != LCD_BAND_TEXT || !line_equal(&b->line, &next)) {
        b->kind = LCD_BAND_TEXT;
        b->line = next;
        b->offset = 0;
        for (unsigned i = 0; i < LCD_SCROLL_LINES; ++i)
            if (scroll_band[i] == id) s->scroll_reset = true; /* new text: scroll from the start */
    }
}

static void band_bar(lcd_scene_t *s, unsigned id, unsigned pct) {
    lcd_band_t *b = &s->band[id];
    b->kind = LCD_BAND_BAR;
    b->pct = (uint8_t)(pct > 100u ? 100u : pct);
    b->fg = pct >= LCD_VOLUME_HIGH_PCT ? COLOR_BAR_HIGH : COLOR_BAR_OK;
    b->line.n = 0;
    b->offset = 0;
}

static bool band_differs(const lcd_band_t *a, const lcd_band_t *b) {
    return a->kind != b->kind || a->pct != b->pct || a->fg != b->fg || a->offset != b->offset ||
           !line_equal(&a->line, &b->line);
}

static bool band_scrolls(const lcd_band_t *b) {
    return b->kind == LCD_BAND_TEXT && b->scroll && text_px(&b->line, b->scale) > b->w;
}

/* How far a line is wider than its box (0 if it fits or does not scroll). */
static unsigned band_overflow(const lcd_band_t *b) {
    if (!band_scrolls(b)) return 0;
    return text_px(&b->line, b->scale) - b->w;
}

static bool rects_overlap(const lcd_band_t *a, const lcd_band_t *b) {
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

bool lcd_scene_update(lcd_scene_t *s, const lcd_info_t *info, uint32_t now_ms) {
    /* Volume popup: only a change while a phone is connected counts (not the 0 -> 100 jump on connect). */
    if (info->link == LCD_LINK_IDLE) {
        s->vol_valid = false;
        s->popup_on = false;
    } else {
        if (s->vol_valid && info->volume != s->last_volume) {
            s->popup_on = true;
            s->popup_until_ms = now_ms + LCD_VOLUME_POPUP_MS;
        }
        s->last_volume = info->volume;
        s->vol_valid = true;
    }
    if (s->popup_on && (int32_t)(s->popup_until_ms - now_ms) <= 0) s->popup_on = false;

    char buf[48];
    const bool idle = info->link == LCD_LINK_IDLE;
    s->idle = idle;

    /* corners (the volume popup is the only thing on the screen while it shows) */
    if (idle || s->popup_on) {
        band_empty(s, LCD_BAND_CODEC);
        band_empty(s, LCD_BAND_VOLUME);
        band_empty(s, LCD_BAND_FORMAT);
        band_empty(s, LCD_BAND_STATE);
    } else {
        const char *codec = info->codec[0] && strcmp(info->codec, "none") != 0 ? info->codec : "Connected";
        band_text(s, LCD_BAND_CODEC, codec, NULL);
        snprintf(buf, sizeof buf, "Vol %u%%", volume_pct(info->volume));
        band_text(s, LCD_BAND_VOLUME, buf, NULL);
        if (info->rate && info->sample_bytes) {
            char rate[16];
            rate_text(rate, sizeof rate, info->rate);
            snprintf(buf, sizeof buf, "%s/%u", rate, (unsigned)info->sample_bytes * 8u);
            band_text(s, LCD_BAND_FORMAT, buf, NULL);
        } else {
            band_empty(s, LCD_BAND_FORMAT);
        }
        const uint8_t icon = icon_for(info);
        band_text(s, LCD_BAND_STATE, state_text(info), &icon);
    }

    /* center: volume popup, or title / artist / album */
    if (s->popup_on) {
        snprintf(buf, sizeof buf, "Volume  %u%%", volume_pct(info->volume));
        band_text(s, LCD_BAND_POPUP, buf, NULL);
        band_bar(s, LCD_BAND_POPUP_BAR, volume_pct(info->volume));
        band_empty(s, LCD_BAND_TITLE);
        band_empty(s, LCD_BAND_ARTIST);
        band_empty(s, LCD_BAND_ALBUM);
    } else {
        const bool has_meta = info->title[0] || info->artist[0] || info->album[0];
        const char *title, *artist, *album;
        if (idle) {
            title = s->name;
            /* "Pairing" and 0..3 dots, padded with spaces so the word does not shift while the dots count up. */
            static const char *const dots[4] = {"Pairing   ", "Pairing.  ", "Pairing.. ", "Pairing..."};
            artist = dots[(now_ms / LCD_PAIRING_DOT_MS) % 4u];
            album = "";
        } else if (!has_meta) {
            title = info->link == LCD_LINK_STREAMING ? "Streaming" : "Connected";
            artist = "No track info";
            album = "";
        } else {
            title = info->title[0] ? info->title : "Unknown title";
            artist = info->artist;
            album = info->album;
        }
        band_text(s, LCD_BAND_TITLE, title, NULL);
        band_text(s, LCD_BAND_ARTIST, artist, NULL);
        band_text(s, LCD_BAND_ALBUM, album, NULL);
        band_empty(s, LCD_BAND_POPUP);
        band_empty(s, LCD_BAND_POPUP_BAR);
    }

    /* Scrolling: the engine decides which line moves and how far. */
    if (s->scroll_reset) {
        lcd_scroll_reset(&s->scroll, now_ms);
        s->scroll_reset = false;
    }
    unsigned overflow[LCD_SCROLL_LINES], offset[LCD_SCROLL_LINES];
    for (unsigned i = 0; i < LCD_SCROLL_LINES; ++i) overflow[i] = band_overflow(&s->band[scroll_band[i]]);
    lcd_scroll_step(&s->scroll, now_ms, overflow, offset);
    for (unsigned i = 0; i < LCD_SCROLL_LINES; ++i) s->band[scroll_band[i]].offset = offset[i];

    /* A cleared band blanks its whole rectangle, so whatever overlaps it has to be drawn again afterwards. */
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) {
        if (s->band[i].kind != LCD_BAND_EMPTY || !lcd_scene_band_dirty(s, i)) continue;
        for (unsigned j = 0; j < LCD_BAND_COUNT; ++j)
            if (j != i && s->band[j].kind != LCD_BAND_EMPTY && rects_overlap(&s->band[i], &s->band[j]))
                s->drawn_valid[j] = false;
    }
    bool dirty = false;
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) dirty |= lcd_scene_band_dirty(s, i);
    return dirty;
}

bool lcd_scene_band_dirty(const lcd_scene_t *s, unsigned band) {
    return band < LCD_BAND_COUNT && (!s->drawn_valid[band] || band_differs(&s->band[band], &s->drawn[band]));
}

unsigned lcd_scene_next_dirty(const lcd_scene_t *s) {
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i)
        if (s->band[i].kind == LCD_BAND_EMPTY && lcd_scene_band_dirty(s, i)) return i;
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i)
        if (lcd_scene_band_dirty(s, i)) return i;
    return LCD_BAND_COUNT;
}

void lcd_scene_band_done(lcd_scene_t *s, unsigned band) {
    if (band >= LCD_BAND_COUNT) return;
    s->drawn[band] = s->band[band];
    s->drawn_valid[band] = true;
}

void lcd_scene_invalidate(lcd_scene_t *s) { memset(s->drawn_valid, 0, sizeof s->drawn_valid); }

bool lcd_scene_animating(const lcd_scene_t *s) {
    if (s->popup_on || s->idle) return true;
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i)
        if (band_scrolls(&s->band[i])) return true;
    return false;
}

/* ------------------------------------------------------------------ draw */
static uint16_t swap16(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

unsigned lcd_render_rows(const lcd_band_t *b, unsigned row0, unsigned rows, uint16_t *out) {
    if (row0 >= b->h) return 0;
    if (row0 + rows > b->h) rows = b->h - row0;
    const unsigned w = b->w;
    const uint16_t bg = swap16(b->bg), fg = swap16(b->fg);
    for (unsigned i = 0; i < w * rows; ++i) out[i] = bg;

    if (b->kind == LCD_BAND_BAR) {
        const unsigned filled = w * b->pct / 100u;
        const uint16_t track = swap16(COLOR_TRACK);
        for (unsigned r = 0; r < rows; ++r)
            for (unsigned x = 0; x < w; ++x) out[r * w + x] = x < filled ? fg : track;
        return rows;
    }
    if (b->kind != LCD_BAND_TEXT || !b->line.n) return rows;

    /* Column bits of the text as seen through the box: bit r = font row r. Static: only the display task
     * calls this, and it keeps 320 bytes off that task's small stack. */
    static uint8_t cols[LCD_WIDTH];
    const unsigned scale = b->scale, cell = CELL * scale, total = b->line.n * cell, width = text_px(&b->line, scale);
    const bool scrolling = b->scroll && width > w;
    unsigned start = 0;
    if (!scrolling && width < w) start = b->align == LCD_ALIGN_CENTER ? (w - width) / 2u : b->align == LCD_ALIGN_RIGHT ? w - width : 0u;
    for (unsigned x = 0; x < w; ++x) {
        unsigned v;
        if (scrolling) {
            v = x + b->offset; /* left aligned, moved left; no wrap-around */
            if (v >= total) {
                cols[x] = 0;
                continue;
            }
        } else {
            if (x < start) {
                cols[x] = 0;
                continue;
            }
            v = x - start;
        }
        cols[x] = v < total ? glyph_column(b->line.g[v / cell], (v % cell) / scale) : 0;
    }
    const unsigned ty = (b->h - 7u * scale) / 2u;
    for (unsigned r = 0; r < rows; ++r) {
        const unsigned rr = row0 + r;
        if (rr < ty || rr >= ty + 7u * scale) continue;
        const unsigned fr = (rr - ty) / scale;
        for (unsigned x = 0; x < w; ++x)
            if ((cols[x] >> fr) & 1u) out[r * w + x] = fg;
    }
    return rows;
}
