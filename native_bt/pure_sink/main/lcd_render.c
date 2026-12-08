/* LCD text rendering and screen layout: see lcd_render.h. No ESP-IDF includes on purpose (host-testable). */
#include "lcd_render.h"

#include <stdio.h>
#include <string.h>

#include "lcd_font.h"
#include "lcd_scroll.h"
#include "lcd_splash.h"

#define ICON_PLAY 95u
#define ICON_PAUSE 96u
#define ICON_STOP 97u
#define GLYPH_COUNT LCD_GLYPH_COUNT
#define GLYPH_SPACE 0u
#define GLYPH_QUESTION ('?' - 0x20)

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xf8u) << 8) | (((g) & 0xfcu) << 3) | ((unsigned)(b) >> 3)))
#define COLOR_BG RGB565(0, 0, 0)
#define COLOR_TITLE RGB565(255, 255, 255)
#define COLOR_ARTIST RGB565(205, 210, 222)
#define COLOR_ALBUM RGB565(205, 215, 208)
#define COLOR_CODEC RGB565(255, 255, 255)
#define COLOR_VOLUME RGB565(255, 255, 255)
#define COLOR_BAR_OK RGB565(255, 255, 255)  /* white: a green bar would vanish into the green gradient */
#define COLOR_NAME RGB565(255, 255, 255)
#define COLOR_PAIRING RGB565(178, 190, 182) /* a bit darker than the name */
#define COLOR_SPLASH RGB565(255, 255, 255)
/* Gradient: near black at the top, Spotify green (#1DB954) at the bottom, eased (t squared) so the text block in
 * the middle stays on a dark background and the green gathers at the bottom. */
#define GRAD_TOP_R 6u
#define GRAD_TOP_G 8u
#define GRAD_TOP_B 10u
#define GRAD_BOT_R 29u
#define GRAD_BOT_G 185u
#define GRAD_BOT_B 84u
#define COLOR_BAR_HIGH RGB565(255, 64, 64)  /* red */
#define COLOR_DIM RGB565(236, 242, 238)
#define COLOR_TRACK RGB565(20, 40, 28)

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

/* Width of a line in pixels. */
static unsigned text_px(const lcd_line_t *l, unsigned face, unsigned scale) { return l->n * lcd_faces[face].w * scale; }

/* ---------------------------------------------------------------- layout */
typedef struct {
    uint16_t x, y, w, h;
    uint8_t face, scale, align;
    bool scroll;
    uint16_t fg;
} slot_t;

#define MARGIN 8u
#define CORNER_W 150u
#define CORNER_H 17u /* profont17 */
#define W_FULL (LCD_WIDTH - 2 * MARGIN)
static const slot_t slots[LCD_BAND_COUNT] = {
    [LCD_BAND_CODEC] = {MARGIN, 4, CORNER_W, CORNER_H, LCD_FACE_17, 1, LCD_ALIGN_LEFT, false, COLOR_CODEC},
    [LCD_BAND_VOLUME] = {LCD_WIDTH - MARGIN - CORNER_W, 4, CORNER_W, CORNER_H, LCD_FACE_17, 1, LCD_ALIGN_RIGHT, false,
                         COLOR_VOLUME},
    [LCD_BAND_FORMAT] = {MARGIN, LCD_HEIGHT - 4 - CORNER_H, CORNER_W, CORNER_H, LCD_FACE_17, 1, LCD_ALIGN_LEFT, false,
                         COLOR_DIM},
    [LCD_BAND_STATE] = {LCD_WIDTH - MARGIN - CORNER_W, LCD_HEIGHT - 4 - CORNER_H, CORNER_W, CORNER_H, LCD_FACE_17, 1,
                        LCD_ALIGN_RIGHT, false, COLOR_DIM},
    [LCD_BAND_TITLE] = {MARGIN, 46, W_FULL, 29, LCD_FACE_29, 1, LCD_ALIGN_CENTER, true, COLOR_TITLE},
    [LCD_BAND_ARTIST] = {MARGIN, 82, W_FULL, 22, LCD_FACE_22, 1, LCD_ALIGN_CENTER, true, COLOR_ARTIST},
    [LCD_BAND_ALBUM] = {MARGIN, 112, W_FULL, 17, LCD_FACE_17, 1, LCD_ALIGN_CENTER, true, COLOR_ALBUM},
    [LCD_BAND_POPUP] = {MARGIN, 48, W_FULL, 44, LCD_FACE_22, 2, LCD_ALIGN_CENTER, false, COLOR_TITLE},
    [LCD_BAND_POPUP_BAR] = {60, 106, 200, 10, LCD_FACE_17, 0, LCD_ALIGN_LEFT, false, COLOR_BAR_OK},
    /* Device name: profont22 doubled (24x44 per character), 8 characters fill 192 of the 304 pixels, centered on
     * the screen both ways. "Pairing..." sits a little below it in profont17. */
    [LCD_BAND_NAME] = {MARGIN, (LCD_HEIGHT - 44) / 2, W_FULL, 44, LCD_FACE_22, 2, LCD_ALIGN_CENTER, false, COLOR_NAME},
    [LCD_BAND_PAIRING] = {MARGIN, (LCD_HEIGHT - 44) / 2 + 44 + 13, W_FULL, 17, LCD_FACE_17, 1, LCD_ALIGN_CENTER, false,
                          COLOR_PAIRING},
    /* Skull at 3x: 144x123, centered. */
    [LCD_BAND_SPLASH] = {(LCD_WIDTH - LCD_SPLASH_W * 3u) / 2u, (LCD_HEIGHT - LCD_SPLASH_H * 3u) / 2u, LCD_SPLASH_W * 3u,
                         LCD_SPLASH_H * 3u, LCD_FACE_17, 3, LCD_ALIGN_CENTER, false, COLOR_SPLASH},
};
/* The scrolling lines take turns in this order (the order of the original sketch). */
static const uint8_t scroll_band[LCD_SCROLL_LINES] = {LCD_BAND_ARTIST, LCD_BAND_TITLE, LCD_BAND_ALBUM};

/* -------------------------------------------------------------- gradient */
static uint16_t swap16(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

static uint16_t gradient_color(unsigned y) {
    if (y > LCD_HEIGHT - 1u) y = LCD_HEIGHT - 1u;
    const unsigned max = LCD_HEIGHT - 1u;
    const unsigned w = (y * y * 256u) / (max * max); /* 0..256 */
    const unsigned r = (GRAD_TOP_R * (256u - w) + GRAD_BOT_R * w) >> 8;
    const unsigned g = (GRAD_TOP_G * (256u - w) + GRAD_BOT_G * w) >> 8;
    const unsigned bl = (GRAD_TOP_B * (256u - w) + GRAD_BOT_B * w) >> 8;
    return RGB565(r, g, bl);
}

uint16_t lcd_background_row(unsigned y) { return swap16(gradient_color(y)); }

/* ---------------------------------------------------------------- status */
static void rate_text(char *out, size_t size, uint32_t rate) {
    if (rate % 1000u == 0) snprintf(out, size, "%ukHz", (unsigned)(rate / 1000u));
    else snprintf(out, size, "%u.%ukHz", (unsigned)(rate / 1000u), (unsigned)((rate % 1000u) / 100u));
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
    b->face = sl->face;
    b->scale = sl->scale;
    b->align = sl->align;
    b->scroll = sl->scroll;
    b->kind = LCD_BAND_EMPTY;
    b->grad = false;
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

static void band_bitmap(lcd_scene_t *s, unsigned id, const uint8_t *bits, unsigned w, unsigned h) {
    lcd_band_t *b = &s->band[id];
    b->kind = LCD_BAND_BITMAP;
    b->bits = bits;
    b->bits_w = (uint8_t)w;
    b->bits_h = (uint8_t)h;
    b->line.n = 0;
    b->offset = 0;
}

static bool band_differs(const lcd_band_t *a, const lcd_band_t *b) {
    return a->kind != b->kind || a->grad != b->grad || a->bits != b->bits || a->pct != b->pct || a->fg != b->fg || a->offset != b->offset ||
           !line_equal(&a->line, &b->line);
}

static bool band_scrolls(const lcd_band_t *b) {
    return b->kind == LCD_BAND_TEXT && b->scroll && text_px(&b->line, b->face, b->scale) > b->w;
}

/* How far a line is wider than its box (0 if it fits or does not scroll). */
static unsigned band_overflow(const lcd_band_t *b) {
    if (!band_scrolls(b)) return 0;
    return text_px(&b->line, b->face, b->scale) - b->w;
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

    /* Power-up: the skull on black for LCD_SPLASH_MS, then the gradient. */
    if (!s->started) {
        s->started = true;
        s->splash_until_ms = now_ms + LCD_SPLASH_MS;
    }
    s->splash = (int32_t)(s->splash_until_ms - now_ms) > 0;
    if (!s->erase_seen) { /* the first info is the baseline */
        s->erase_seen = true;
        s->last_erase_count = info->erase_count;
    } else if (info->erase_count != s->last_erase_count) {
        s->last_erase_count = info->erase_count;
        s->notice_on = true;
        s->notice_until_ms = now_ms + LCD_NOTICE_MS;
    }
    if (s->notice_on && (int32_t)(s->notice_until_ms - now_ms) <= 0) s->notice_on = false;
    if (s->gradient == s->splash) { /* background changes: the display repaints it, every band is drawn again */
        s->gradient = !s->splash;
        s->bg_dirty = true;
        lcd_scene_invalidate(s);
    }
    if (idle && !s->splash) {
        if (!s->idle_timing) {
            s->idle_timing = true;
            s->idle_since_ms = now_ms;
        }
    } else {
        s->idle_timing = false;
    }

    if (s->splash) {
        for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) band_empty(s, i);
        band_bitmap(s, LCD_BAND_SPLASH, lcd_splash_bits, LCD_SPLASH_W, LCD_SPLASH_H);
        s->band[LCD_BAND_SPLASH].fg = COLOR_SPLASH;
    } else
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
        if (info->rate) {
            char rate[16];
            rate_text(rate, sizeof rate, info->rate);
            /* The bit depth only where the codec fixes it. LDAC and aptX HD carry 24 bit whatever the source file
             * was, so they show the bitrate instead (the link says nothing about the source). */
            if (info->bits) snprintf(buf, sizeof buf, "%s/%ubit", rate, (unsigned)info->bits);
            else if (info->kbps) snprintf(buf, sizeof buf, "%s %ukbps", rate, (unsigned)info->kbps);
            else snprintf(buf, sizeof buf, "%s", rate);
            band_text(s, LCD_BAND_FORMAT, buf, NULL);
        } else {
            band_empty(s, LCD_BAND_FORMAT);
        }
        const uint8_t icon = icon_for(info);
        band_text(s, LCD_BAND_STATE, state_text(info), &icon);
    }

    /* center: volume popup, or title / artist / album */
    if (s->splash) {
        /* nothing else: the splash band is set above */
    } else if (s->popup_on) {
        snprintf(buf, sizeof buf, "Volume  %u%%", volume_pct(info->volume));
        band_text(s, LCD_BAND_POPUP, buf, NULL);
        band_bar(s, LCD_BAND_POPUP_BAR, volume_pct(info->volume));
        band_empty(s, LCD_BAND_NAME);
        band_empty(s, LCD_BAND_PAIRING);
        band_empty(s, LCD_BAND_SPLASH);
        band_empty(s, LCD_BAND_TITLE);
        band_empty(s, LCD_BAND_ARTIST);
        band_empty(s, LCD_BAND_ALBUM);
    } else {
        const bool has_meta = info->title[0] || info->artist[0] || info->album[0];
        band_empty(s, LCD_BAND_SPLASH);
        if (idle) {
            /* The name first; "Pairing" and 0..3 dots follow LCD_PAIRING_DELAY_MS later, padded with spaces so the
             * word does not shift while the dots count up. */
            static const char *const dots[4] = {"Pairing   ", "Pairing.  ", "Pairing.. ", "Pairing..."};
            band_text(s, LCD_BAND_NAME, s->name, NULL);
            const uint32_t idle_for = now_ms - s->idle_since_ms;
            if (s->notice_on)
                band_text(s, LCD_BAND_PAIRING, "Paired devices erased", NULL);
            else if (idle_for >= LCD_PAIRING_DELAY_MS)
                band_text(s, LCD_BAND_PAIRING, dots[((idle_for - LCD_PAIRING_DELAY_MS) / LCD_PAIRING_DOT_MS) % 4u], NULL);
            else
                band_empty(s, LCD_BAND_PAIRING);
            band_empty(s, LCD_BAND_TITLE);
            band_empty(s, LCD_BAND_ARTIST);
            band_empty(s, LCD_BAND_ALBUM);
        } else {
            const char *title, *artist, *album;
            if (!has_meta) {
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
            band_empty(s, LCD_BAND_NAME);
            band_empty(s, LCD_BAND_PAIRING);
        }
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

    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) s->band[i].grad = s->gradient;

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
    if (s->popup_on || s->idle || s->splash) return true; /* idle: the name -> pairing delay and the dots; splash: its end */
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i)
        if (band_scrolls(&s->band[i])) return true;
    return false;
}

/* ------------------------------------------------------------------ draw */
unsigned lcd_render_rows(const lcd_band_t *b, unsigned row0, unsigned rows, uint16_t *out) {
    if (row0 >= b->h) return 0;
    if (row0 + rows > b->h) rows = b->h - row0;
    const unsigned w = b->w;
    const uint16_t bg = swap16(b->bg), fg = swap16(b->fg);
    for (unsigned r = 0; r < rows; ++r) {
        const uint16_t c = b->grad ? lcd_background_row(b->y + row0 + r) : bg;
        for (unsigned x = 0; x < w; ++x) out[r * w + x] = c;
    }

    if (b->kind == LCD_BAND_BITMAP && b->bits && b->scale) {
        const unsigned sc = b->scale, stride = (b->bits_w + 7u) / 8u, pw = b->bits_w * sc, ph = b->bits_h * sc;
        const unsigned x0 = pw < w ? (w - pw) / 2u : 0u, y0 = ph < b->h ? (b->h - ph) / 2u : 0u;
        for (unsigned r = 0; r < rows; ++r) {
            const unsigned rr = row0 + r;
            if (rr < y0 || rr >= y0 + ph) continue;
            const unsigned sy = (rr - y0) / sc;
            for (unsigned x = x0; x < x0 + pw && x < w; ++x) {
                const unsigned sx = (x - x0) / sc;
                if ((b->bits[sy * stride + sx / 8u] >> (sx % 8u)) & 1u) out[r * w + x] = fg;
            }
        }
        return rows;
    }

    if (b->kind == LCD_BAND_BAR) {
        const unsigned filled = w * b->pct / 100u;
        const uint16_t track = swap16(COLOR_TRACK);
        for (unsigned r = 0; r < rows; ++r)
            for (unsigned x = 0; x < w; ++x) out[r * w + x] = x < filled ? fg : track;
        return rows;
    }
    if (b->kind != LCD_BAND_TEXT || !b->line.n) return rows;

    /* Column bits of the text as seen through the box: bit r = font row r. Static: only the display task
     * calls this, and it keeps 1.3 KB off that task's small stack. */
    static uint32_t cols[LCD_WIDTH];
    const lcd_face_t *face = &lcd_faces[b->face];
    const unsigned scale = b->scale, cell = face->w * scale, total = b->line.n * cell, width = total;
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
        if (v >= total) {
            cols[x] = 0;
            continue;
        }
        const unsigned g = b->line.g[v / cell];
        cols[x] = g < GLYPH_COUNT ? face->cols[g * face->w + (v % cell) / scale] : 0;
    }
    const unsigned fh = face->h * scale;
    const unsigned ty = b->h > fh ? (b->h - fh) / 2u : 0u;
    for (unsigned r = 0; r < rows; ++r) {
        const unsigned rr = row0 + r;
        if (rr < ty || rr >= ty + fh) continue;
        const unsigned fr = (rr - ty) / scale;
        for (unsigned x = 0; x < w; ++x)
            if ((cols[x] >> fr) & 1u) out[r * w + x] = fg;
    }
    return rows;
}
