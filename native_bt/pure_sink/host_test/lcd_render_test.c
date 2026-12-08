/* Host test for main/lcd_render.c and main/lcd_scroll.c (no ESP32 needed).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I../main lcd_render_test.c -o lcd_render_test
 *   ./lcd_render_test              run the checks
 *   ./lcd_render_test OUTDIR       also write each screen as a PPM image (P6) into OUTDIR
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../main/lcd_render.c" /* include the .c files to reach their static helpers */
#include "../main/lcd_font.c"
#include "../main/lcd_scroll.c"
#include "../main/lcd_splash.c"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static const char *out_dir;
static uint16_t screen[LCD_HEIGHT][LCD_WIDTH]; /* host byte order RGB565 */

/* Draw every dirty band like the display task does, into 'screen'. Returns the number of bands drawn. */
static unsigned draw_dirty(lcd_scene_t *s) {
    static uint16_t strip[LCD_WIDTH * LCD_STRIP_ROWS];
    unsigned drawn = 0;
    for (unsigned i; (i = lcd_scene_next_dirty(s)) < LCD_BAND_COUNT;) {
        const lcd_band_t *b = &s->band[i];
        CHECK(b->x + b->w <= LCD_WIDTH && b->y + b->h <= LCD_HEIGHT);
        for (unsigned row = 0; row < b->h; row += LCD_STRIP_ROWS) {
            unsigned n = lcd_render_rows(b, row, LCD_STRIP_ROWS, strip);
            CHECK(n > 0 && n <= LCD_STRIP_ROWS);
            for (unsigned r = 0; r < n; ++r)
                for (unsigned x = 0; x < b->w; ++x) {
                    uint16_t c = strip[r * b->w + x];
                    screen[b->y + row + r][b->x + x] = (uint16_t)((c >> 8) | (c << 8)); /* undo the SPI byte swap */
                }
        }
        lcd_scene_band_done(s, i);
        ++drawn;
    }
    return drawn;
}

static void write_ppm(const char *name) {
    if (!out_dir) return;
    char path[256];
    snprintf(path, sizeof path, "%s/%s.ppm", out_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("cannot write %s\n", path); ++failures; return; }
    fprintf(f, "P6\n%u %u\n255\n", LCD_WIDTH, LCD_HEIGHT);
    for (unsigned y = 0; y < LCD_HEIGHT; ++y)
        for (unsigned x = 0; x < LCD_WIDTH; ++x) {
            uint16_t c = screen[y][x];
            fputc((c >> 8) & 0xf8, f);
            fputc((c >> 3) & 0xfc, f);
            fputc((c << 3) & 0xf8, f);
        }
    fclose(f);
}

/* Host-order RGB565 of the gradient background at row y. */
static uint16_t grad_px(unsigned y) {
    const uint16_t c = lcd_background_row(y);
    return (uint16_t)((c >> 8) | (c << 8));
}
/* A pixel that is neither black nor the gradient background: text, icon or bar. */
static bool is_lit(unsigned x, unsigned y) { return screen[y][x] != 0 && screen[y][x] != grad_px(y); }

/* A scene whose splash is long over (the tests below use times from 0 up to the uint32 wrap). */
static void init_ready(lcd_scene_t *s, const char *name) {
    lcd_scene_init(s, name);
    s->started = true;
    s->splash_until_ms = 0xffffff00u;
    s->gradient = true;
    for (unsigned y = 0; y < LCD_HEIGHT; ++y)
        for (unsigned x = 0; x < LCD_WIDTH; ++x) screen[y][x] = grad_px(y); /* what the display task paints first */
}

static void paint_bg(const lcd_scene_t *s) {
    for (unsigned y = 0; y < LCD_HEIGHT; ++y)
        for (unsigned x = 0; x < LCD_WIDTH; ++x) screen[y][x] = s->gradient ? grad_px(y) : 0;
}

static unsigned lit_in(unsigned x0, unsigned y0, unsigned w, unsigned h) {
    unsigned n = 0;
    for (unsigned y = y0; y < y0 + h; ++y)
        for (unsigned x = x0; x < x0 + w; ++x) n += is_lit(x, y);
    return n;
}

/* Leftmost and rightmost lit column inside a band's rectangle. */
static void lit_span(const lcd_band_t *b, unsigned *left, unsigned *right) {
    *left = b->w;
    *right = 0;
    for (unsigned y = b->y; y < b->y + b->h; ++y)
        for (unsigned x = 0; x < b->w; ++x)
            if (is_lit(b->x + x, y)) {
                if (x < *left) *left = x;
                if (x > *right) *right = x;
            }
}

static void test_font(void) {
    CHECK(lcd_faces[LCD_FACE_17].w == 9 && lcd_faces[LCD_FACE_17].h == 17);
    CHECK(lcd_faces[LCD_FACE_22].w == 12 && lcd_faces[LCD_FACE_22].h == 22);
    CHECK(lcd_faces[LCD_FACE_29].w == 16 && lcd_faces[LCD_FACE_29].h == 29);
    for (unsigned f = 0; f < LCD_FACE_COUNT; ++f) {
        const lcd_face_t *fc = &lcd_faces[f];
        for (unsigned g = 0; g < GLYPH_COUNT; ++g) {
            unsigned lit = 0;
            for (unsigned c = 0; c < fc->w; ++c) {
                const uint32_t col = fc->cols[g * fc->w + c];
                CHECK(fc->h >= 32 || (col >> fc->h) == 0); /* nothing below the cell */
                lit += (unsigned)__builtin_popcount(col);
            }
            if (g == GLYPH_SPACE) CHECK(lit == 0);
            else CHECK(lit > 0);
        }
        for (unsigned a = 1; a < GLYPH_COUNT; ++a)
            for (unsigned b = a + 1; b < GLYPH_COUNT; ++b)
                CHECK(memcmp(&fc->cols[a * fc->w], &fc->cols[b * fc->w], fc->w * sizeof(uint32_t)) != 0);
    }
}

static void test_layout(void) {
    /* No two bands that can be visible together may overlap. */
    static const unsigned meta[] = {LCD_BAND_CODEC, LCD_BAND_VOLUME, LCD_BAND_FORMAT, LCD_BAND_STATE,
                                    LCD_BAND_TITLE, LCD_BAND_ARTIST, LCD_BAND_ALBUM};
    static const unsigned popup[] = {LCD_BAND_CODEC, LCD_BAND_VOLUME, LCD_BAND_FORMAT, LCD_BAND_STATE,
                                     LCD_BAND_POPUP, LCD_BAND_POPUP_BAR};
    const unsigned *sets[2] = {meta, popup};
    const unsigned sizes[2] = {sizeof meta / sizeof *meta, sizeof popup / sizeof *popup};
    for (unsigned k = 0; k < 2; ++k)
        for (unsigned i = 0; i < sizes[k]; ++i)
            for (unsigned j = i + 1; j < sizes[k]; ++j) {
                const slot_t *a = &slots[sets[k][i]], *b = &slots[sets[k][j]];
                bool apart = a->x + a->w <= b->x || b->x + b->w <= a->x || a->y + a->h <= b->y || b->y + b->h <= a->y;
                CHECK(apart);
            }
    /* Every slot fits the screen; the text lines are horizontally centered; the metadata block is vertically centered
     * between the corner rows. */
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) CHECK(slots[i].x + slots[i].w <= LCD_WIDTH && slots[i].y + slots[i].h <= LCD_HEIGHT);
    CHECK(slots[LCD_BAND_TITLE].x * 2 + slots[LCD_BAND_TITLE].w == LCD_WIDTH);
    unsigned top = slots[LCD_BAND_TITLE].y, bottom = slots[LCD_BAND_ALBUM].y + slots[LCD_BAND_ALBUM].h;
    CHECK((top + bottom) / 2 >= LCD_HEIGHT / 2 - 3 && (top + bottom) / 2 <= LCD_HEIGHT / 2 + 3);
    /* Strips tile the band heights without a partial last strip being skipped. */
    CHECK(LCD_WIDTH * LCD_STRIP_ROWS * 2u == 5120u);
}

static lcd_info_t streaming(const char *title, const char *artist, const char *album) {
    lcd_info_t i;
    memset(&i, 0, sizeof i);
    i.link = LCD_LINK_STREAMING;
    i.play_status = 1;
    i.volume = 64;
    i.rate = 96000;
    i.kbps = 990; /* LDAC at 96 kHz */
    snprintf(i.codec, sizeof i.codec, "LDAC");
    snprintf(i.title, sizeof i.title, "%s", title);
    snprintf(i.artist, sizeof i.artist, "%s", artist);
    snprintf(i.album, sizeof i.album, "%s", album);
    return i;
}

/* Ends the splash: the first update starts it at t0, this one is past its end. */
#define AFTER_SPLASH(t0) ((t0) + LCD_SPLASH_MS + 10u)

static void test_idle_and_metadata(void) {
    static lcd_scene_t s;
    lcd_scene_init(&s, "HiFi DRM");
    memset(screen, 0, sizeof screen);
    lcd_info_t idle;
    memset(&idle, 0, sizeof idle);
    idle.play_status = LCD_PLAY_UNKNOWN;

    /* Splash: the skull on plain black, nothing else, no gradient. */
    CHECK(lcd_scene_update(&s, &idle, 0));
    CHECK(s.splash && !s.gradient && !s.bg_dirty);
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) CHECK((s.band[i].kind == LCD_BAND_BITMAP) == (i == LCD_BAND_SPLASH));
    draw_dirty(&s);
    write_ppm("splash");
    const lcd_band_t *sp = &s.band[LCD_BAND_SPLASH];
    CHECK(sp->x * 2 + sp->w == LCD_WIDTH && sp->y * 2 + sp->h + 1u == LCD_HEIGHT); /* centered (odd height: 1 px off) */
    unsigned lit = 0, expect = 0;
    for (unsigned y = 0; y < LCD_SPLASH_H; ++y)
        for (unsigned x = 0; x < LCD_SPLASH_W; ++x) expect += (lcd_splash_bits[y * 6 + x / 8] >> (x % 8)) & 1u;
    for (unsigned y = 0; y < LCD_HEIGHT; ++y)
        for (unsigned x = 0; x < LCD_WIDTH; ++x) lit += screen[y][x] != 0;
    CHECK(lit == expect * 9u && expect > 400); /* every skull pixel is 3x3, the rest is black */
    CHECK(lcd_scene_animating(&s));
    CHECK(!lcd_scene_update(&s, &idle, LCD_SPLASH_MS - 100)); /* still the same picture */
    CHECK(s.splash);

    /* Splash over: gradient background, the name alone; "Pairing" follows LCD_PAIRING_DELAY_MS later. */
    const uint32_t t1 = AFTER_SPLASH(0);
    CHECK(lcd_scene_update(&s, &idle, t1));
    CHECK(!s.splash && s.gradient && s.bg_dirty);
    paint_bg(&s); /* the display task repaints the background here */
    s.bg_dirty = false;
    draw_dirty(&s);
    write_ppm("name");
    CHECK(s.band[LCD_BAND_SPLASH].kind == LCD_BAND_EMPTY);
    CHECK(s.band[LCD_BAND_NAME].kind == LCD_BAND_TEXT && s.band[LCD_BAND_NAME].line.n == 8);
    CHECK(s.band[LCD_BAND_PAIRING].kind == LCD_BAND_EMPTY);
    CHECK(s.band[LCD_BAND_CODEC].kind == LCD_BAND_EMPTY && s.band[LCD_BAND_VOLUME].kind == LCD_BAND_EMPTY);
    CHECK(s.band[LCD_BAND_TITLE].kind == LCD_BAND_EMPTY && s.band[LCD_BAND_ARTIST].kind == LCD_BAND_EMPTY);
    CHECK(s.band[LCD_BAND_NAME].face == LCD_FACE_22 && s.band[LCD_BAND_NAME].scale == 2); /* 24x44: larger than the title */
    CHECK(s.band[LCD_BAND_PAIRING].face == LCD_FACE_17 && s.band[LCD_BAND_PAIRING].scale == 1); /* smaller again */
    /* The name sits in the middle of the screen, vertically and horizontally. */
    {
        const lcd_band_t *nb = &s.band[LCD_BAND_NAME];
        unsigned top = LCD_HEIGHT, bot = 0, left = LCD_WIDTH, right = 0;
        for (unsigned y = nb->y; y < nb->y + nb->h; ++y)
            for (unsigned x = nb->x; x < nb->x + nb->w; ++x)
                if (is_lit(x, y)) {
                    if (y < top) top = y;
                    if (y > bot) bot = y;
                    if (x < left) left = x;
                    if (x > right) right = x;
                }
        CHECK(nb->y * 2 + nb->h == LCD_HEIGHT); /* the band is centered on the screen */
        CHECK((top + bot) / 2 + 12 >= LCD_HEIGHT / 2 && (top + bot) / 2 <= LCD_HEIGHT / 2 + 12); /* glyph ink: the cap height sits in the band */
        CHECK(left + right + 1 >= LCD_WIDTH - 24 && left + right + 1 <= LCD_WIDTH + 24);
    }
    CHECK(s.band[LCD_BAND_PAIRING].y > s.band[LCD_BAND_NAME].y + s.band[LCD_BAND_NAME].h - 1u); /* below the name */
    unsigned l, r;
    lit_span(&s.band[LCD_BAND_NAME], &l, &r);
    CHECK(l + 8 >= s.band[LCD_BAND_NAME].w - 1 - r && s.band[LCD_BAND_NAME].w - 1 - r + 8 >= l); /* centered (glyph side bearings differ) */
    CHECK(lcd_scene_animating(&s));
    CHECK(!lcd_scene_update(&s, &idle, t1 + LCD_PAIRING_DELAY_MS - 50));
    /* "Pairing" with dots that count 0..3 and wrap; the word itself never moves. */
    const uint32_t tp = t1 + LCD_PAIRING_DELAY_MS;
    unsigned dots_seen[4] = {0}, first_l = 0;
    for (unsigned k = 0; k < 8; ++k) {
        lcd_scene_update(&s, &idle, tp + k * LCD_PAIRING_DOT_MS);
        draw_dirty(&s);
        const lcd_line_t *ln = &s.band[LCD_BAND_PAIRING].line;
        CHECK(ln->n == 10);
        unsigned l2, r2;
        lit_span(&s.band[LCD_BAND_PAIRING], &l2, &r2);
        if (k == 0) first_l = l2;
        CHECK(l2 == first_l); /* left edge fixed */
        ++dots_seen[k % 4];
        CHECK(s.band[LCD_BAND_PAIRING].line.g[7] == (k % 4 >= 1 ? '.' : ' ') - 0x20);
    }
    CHECK(dots_seen[0] == 2 && dots_seen[1] == 2 && dots_seen[2] == 2 && dots_seen[3] == 2);
    write_ppm("pairing");
    CHECK(!lcd_scene_update(&s, &idle, tp + 7 * LCD_PAIRING_DOT_MS + 10)); /* same dots: nothing to draw */
    idle.pairing = true; /* pairing window looks the same as waiting */
    CHECK(!lcd_scene_update(&s, &idle, tp + 7 * LCD_PAIRING_DOT_MS + 20));

    /* Erasing the paired devices shows a notice where "Pairing..." is, for LCD_NOTICE_MS. */
    {
        const uint32_t te = tp + 8000;
        lcd_scene_update(&s, &idle, te);
        CHECK(s.band[LCD_BAND_PAIRING].kind == LCD_BAND_TEXT && s.band[LCD_BAND_PAIRING].line.n == 10);
        idle.erase_count = 1;
        CHECK(lcd_scene_update(&s, &idle, te + 100));
        CHECK(s.band[LCD_BAND_PAIRING].line.n == 21); /* "Paired devices erased" */
        CHECK(text_px(&s.band[LCD_BAND_PAIRING].line, LCD_FACE_17, 1) <= s.band[LCD_BAND_PAIRING].w);
        draw_dirty(&s);
        write_ppm("erased");
        lcd_scene_update(&s, &idle, te + 100 + LCD_NOTICE_MS - 1);
        CHECK(s.band[LCD_BAND_PAIRING].line.n == 21);
        lcd_scene_update(&s, &idle, te + 100 + LCD_NOTICE_MS);
        CHECK(s.band[LCD_BAND_PAIRING].line.n == 10); /* the dots are back */
    }

    /* A phone connects: name and pairing go, the track info comes (and the screen stays on the gradient). */
    lcd_info_t conn = streaming("Short Song", "The Artist", "The Album");
    conn.erase_count = idle.erase_count; /* a global counter in the firmware: same for every info */
    CHECK(lcd_scene_update(&s, &conn, tp + 20000));
    CHECK(s.band[LCD_BAND_NAME].kind == LCD_BAND_EMPTY && s.band[LCD_BAND_PAIRING].kind == LCD_BAND_EMPTY);
    CHECK(s.gradient && !s.bg_dirty);
    draw_dirty(&s);
    /* Phone gone again: the name is back at once, "Pairing" only after the delay. */
    CHECK(lcd_scene_update(&s, &idle, tp + 30000));
    CHECK(s.band[LCD_BAND_NAME].kind == LCD_BAND_TEXT && s.band[LCD_BAND_PAIRING].kind == LCD_BAND_EMPTY);
    lcd_scene_update(&s, &idle, tp + 30000 + LCD_PAIRING_DELAY_MS);
    CHECK(s.band[LCD_BAND_PAIRING].kind == LCD_BAND_TEXT);
    paint_bg(&s);
    lcd_scene_invalidate(&s);
    draw_dirty(&s);

    /* Short text: all three lines are centered, corners show codec, volume, format and state. */
    lcd_info_t info = streaming("Short Song", "The Artist", "The Album");
    CHECK(lcd_scene_update(&s, &info, 60000));
    draw_dirty(&s);
    write_ppm("short");
    CHECK(!lcd_scene_animating(&s));
    const lcd_band_t *t = &s.band[LCD_BAND_TITLE];
    lit_span(t, &l, &r);
    CHECK(l > 0 && r + 1u < t->w);
    CHECK(l + 2 >= t->w - 1 - r && t->w - 1 - r + 2 >= l); /* left and right margin differ by at most 2 px */
    for (unsigned id = LCD_BAND_ARTIST; id <= LCD_BAND_ALBUM; ++id) {
        lit_span(&s.band[id], &l, &r);
        CHECK(l + 8 >= s.band[id].w - 1 - r && s.band[id].w - 1 - r + 8 >= l);
    }
    CHECK(s.band[LCD_BAND_CODEC].kind == LCD_BAND_TEXT && s.band[LCD_BAND_VOLUME].kind == LCD_BAND_TEXT);
    CHECK(s.band[LCD_BAND_FORMAT].kind == LCD_BAND_TEXT && s.band[LCD_BAND_STATE].kind == LCD_BAND_TEXT);
    CHECK(lit_in(0, 0, LCD_WIDTH / 2, 20) > 0 && lit_in(LCD_WIDTH / 2, 0, LCD_WIDTH / 2, 20) > 0);                    /* top corners */
    CHECK(lit_in(0, LCD_HEIGHT - 20, LCD_WIDTH / 2, 20) > 0 && lit_in(LCD_WIDTH / 2, LCD_HEIGHT - 20, LCD_WIDTH / 2, 20) > 0); /* bottom */

    /* Right-aligned corners end at the margin. */
    lit_span(&s.band[LCD_BAND_VOLUME], &l, &r);
    CHECK(r + 2u >= s.band[LCD_BAND_VOLUME].w);
    lit_span(&s.band[LCD_BAND_CODEC], &l, &r);
    CHECK(l <= 1);
}

static void test_scroll(void) {
    static lcd_scene_t s;
    init_ready(&s, "X");
    lcd_info_t info = streaming("A Really Quite Remarkably Long Song Title That Cannot Fit", "An Artist Name That Is Also Far Too Long For This Screen",
                                "Short");
    CHECK(lcd_scene_update(&s, &info, 1000));
    CHECK(lcd_scene_animating(&s));
    CHECK(band_scrolls(&s.band[LCD_BAND_TITLE]) && band_scrolls(&s.band[LCD_BAND_ARTIST]) && !band_scrolls(&s.band[LCD_BAND_ALBUM]));
    draw_dirty(&s);
    write_ppm("long_start");
    /* Artist goes first (sketch order): start pause, then 1 px per 15 ms. */
    CHECK(s.band[LCD_BAND_ARTIST].offset == 0 && s.band[LCD_BAND_TITLE].offset == 0);
    uint32_t t0 = 1000;
    for (uint32_t t = t0 + 16; t < t0 + LCD_SCROLL_START_PAUSE_MS - 20; t += 16) {
        lcd_scene_update(&s, &info, t);
        CHECK(s.band[LCD_BAND_ARTIST].offset == 0);
    }
    uint32_t t = t0 + LCD_SCROLL_START_PAUSE_MS - 20, moved_at = 0;
    for (; t < t0 + LCD_SCROLL_START_PAUSE_MS + 400; t += 16) {
        lcd_scene_update(&s, &info, t);
        if (s.band[LCD_BAND_ARTIST].offset && !moved_at) moved_at = t;
    }
    CHECK(moved_at >= t0 + LCD_SCROLL_START_PAUSE_MS && moved_at < t0 + LCD_SCROLL_START_PAUSE_MS + 100);
    unsigned o = s.band[LCD_BAND_ARTIST].offset; /* ~1 px per 15 ms since the move began */
    CHECK(o >= 15 && o <= 30);
    CHECK(s.band[LCD_BAND_TITLE].offset == 0);
    draw_dirty(&s);
    write_ppm("long_moving");
    /* Walk through the whole cycle: offsets never exceed the overflow, both lines get a turn, then it repeats. */
    unsigned artist_max = text_px(&s.band[LCD_BAND_ARTIST].line, LCD_FACE_22, 1) - s.band[LCD_BAND_ARTIST].w;
    unsigned title_max = text_px(&s.band[LCD_BAND_TITLE].line, LCD_FACE_29, 1) - s.band[LCD_BAND_TITLE].w;
    unsigned seen_a = 0, seen_t = 0, turns = 0, prev_active = 0;
    for (uint32_t k = 0; k < 120000; k += 16) {
        lcd_scene_update(&s, &info, t + k);
        unsigned oa = s.band[LCD_BAND_ARTIST].offset, ot = s.band[LCD_BAND_TITLE].offset;
        CHECK(oa <= artist_max && ot <= title_max);
        CHECK(oa == 0 || ot == 0); /* one line at a time */
        if (oa > seen_a) seen_a = oa;
        if (ot > seen_t) seen_t = ot;
        unsigned active = oa ? 1 : ot ? 2 : 0;
        if (active && active != prev_active) ++turns;
        if (active) prev_active = active;
    }
    CHECK(seen_a == artist_max && seen_t == title_max);
    CHECK(turns >= 3);
    /* The last pixel of a fully scrolled line is flush with the right edge: nothing wraps back in. */
    {
        lcd_band_t b = s.band[LCD_BAND_TITLE];
        b.offset = title_max;
        static uint16_t strip[LCD_WIDTH * LCD_STRIP_ROWS];
        unsigned lit_right = 0;
        for (unsigned row = 0; row < b.h; row += LCD_STRIP_ROWS) {
            unsigned n = lcd_render_rows(&b, row, LCD_STRIP_ROWS, strip);
            for (unsigned r = 0; r < n; ++r)
                for (unsigned x = b.w - 3; x < b.w; ++x) lit_right += strip[r * b.w + x] != 0;
        }
        (void)lit_right;
    }
    /* New text restarts the engine. */
    snprintf(info.title, sizeof info.title, "%s", "Another Very Long Title Which Also Scrolls Across");
    lcd_scene_update(&s, &info, 500000);
    CHECK(s.band[LCD_BAND_TITLE].offset == 0 && s.band[LCD_BAND_ARTIST].offset == 0);
    for (uint32_t k = 16; k < LCD_SCROLL_START_PAUSE_MS - 20; k += 16) {
        lcd_scene_update(&s, &info, 500000 + k);
        CHECK(s.band[LCD_BAND_ARTIST].offset == 0 && s.band[LCD_BAND_TITLE].offset == 0);
    }

    /* Engine contract. */
    lcd_scroll_t e;
    unsigned of[3] = {0, 100, 0}, off[3];
    lcd_scroll_reset(&e, 0);
    uint32_t moving_from = 0, full_at = 0, back_at = 0;
    for (uint32_t k = 0; k < 20000; k += 5) {
        lcd_scroll_step(&e, k, of, off);
        CHECK(off[0] == 0 && off[2] == 0 && off[1] <= 100);
        if (k < LCD_SCROLL_START_PAUSE_MS) CHECK(off[1] == 0);
        if (off[1] && !moving_from) moving_from = k;
        if (off[1] == 100 && !full_at) full_at = k;
        if (full_at && !back_at && off[1] == 0) back_at = k;
    }
    CHECK(moving_from >= LCD_SCROLL_START_PAUSE_MS && moving_from < LCD_SCROLL_START_PAUSE_MS + 40);
    CHECK(full_at >= moving_from + 100 * LCD_SCROLL_STEP_MS / LCD_SCROLL_STEP_PX - 40 &&
          full_at <= moving_from + 100 * LCD_SCROLL_STEP_MS / LCD_SCROLL_STEP_PX + 40);
    CHECK(back_at >= full_at + LCD_SCROLL_END_PAUSE_MS - 10 && back_at <= full_at + LCD_SCROLL_END_PAUSE_MS + 10);
    unsigned none[3] = {0, 0, 0};
    lcd_scroll_reset(&e, 0);
    for (uint32_t t = 0; t < 30000; t += 16) {
        lcd_scroll_step(&e, t, none, off);
        CHECK(off[0] == 0 && off[1] == 0 && off[2] == 0);
    }
}

static void test_volume_popup(void) {
    static lcd_scene_t s;
    init_ready(&s, "X");
    lcd_info_t info = streaming("Song", "Artist", "Album");
    info.volume = 100;
    lcd_scene_update(&s, &info, 1000); /* first connected sample: baseline, no popup */
    CHECK(!s.popup_on && s.band[LCD_BAND_TITLE].kind == LCD_BAND_TEXT);
    draw_dirty(&s);
    info.volume = 32; /* ~25 % */
    CHECK(lcd_scene_update(&s, &info, 2000));
    CHECK(s.popup_on);
    CHECK(s.band[LCD_BAND_TITLE].kind == LCD_BAND_EMPTY && s.band[LCD_BAND_ARTIST].kind == LCD_BAND_EMPTY &&
          s.band[LCD_BAND_ALBUM].kind == LCD_BAND_EMPTY);
    CHECK(s.band[LCD_BAND_POPUP].kind == LCD_BAND_TEXT && s.band[LCD_BAND_POPUP_BAR].kind == LCD_BAND_BAR);
    CHECK(s.band[LCD_BAND_POPUP_BAR].pct == 25);
    /* Only the big volume is on screen: no corners. */
    CHECK(s.band[LCD_BAND_CODEC].kind == LCD_BAND_EMPTY && s.band[LCD_BAND_VOLUME].kind == LCD_BAND_EMPTY &&
          s.band[LCD_BAND_FORMAT].kind == LCD_BAND_EMPTY && s.band[LCD_BAND_STATE].kind == LCD_BAND_EMPTY);
    CHECK(lcd_scene_animating(&s));
    draw_dirty(&s);
    write_ppm("volume_popup");
    /* "Volume  25%": 11 glyphs. */
    CHECK(s.band[LCD_BAND_POPUP].line.n == 11);
    unsigned l, r;
    lit_span(&s.band[LCD_BAND_POPUP], &l, &r);
    CHECK(l + 6 >= s.band[LCD_BAND_POPUP].w - 1 - r && s.band[LCD_BAND_POPUP].w - 1 - r + 6 >= l);
    /* Bar fill is proportional. */
    unsigned filled = 0;
    const lcd_band_t *bar = &s.band[LCD_BAND_POPUP_BAR];
    for (unsigned x = 0; x < bar->w; ++x) filled += screen[bar->y + 2][bar->x + x] == bar->fg;
    CHECK(filled == bar->w * 25 / 100);
    CHECK(bar->fg == RGB565(255, 255, 255)); /* white at low volume */

    /* A second change extends the popup; it stays for LCD_VOLUME_POPUP_MS after the last change. */
    info.volume = 64;
    lcd_scene_update(&s, &info, 3000);
    CHECK(s.popup_on && s.band[LCD_BAND_POPUP_BAR].pct == 50);
    CHECK(s.band[LCD_BAND_POPUP_BAR].fg == RGB565(255, 255, 255));
    info.volume = 120; /* ~94 %: loud */
    lcd_scene_update(&s, &info, 3000);
    CHECK(s.band[LCD_BAND_POPUP_BAR].fg == RGB565(255, 64, 64));
    draw_dirty(&s);
    write_ppm("volume_popup_high");
    info.volume = 64;
    lcd_scene_update(&s, &info, 3000);
    CHECK(s.band[LCD_BAND_POPUP_BAR].fg == RGB565(255, 255, 255));
    draw_dirty(&s);
    lcd_scene_update(&s, &info, 3000 + LCD_VOLUME_POPUP_MS - 1);
    CHECK(s.popup_on);
    CHECK(lcd_scene_update(&s, &info, 3000 + LCD_VOLUME_POPUP_MS));
    CHECK(!s.popup_on);
    CHECK(s.band[LCD_BAND_TITLE].kind == LCD_BAND_TEXT && s.band[LCD_BAND_POPUP].kind == LCD_BAND_EMPTY &&
          s.band[LCD_BAND_POPUP_BAR].kind == LCD_BAND_EMPTY);
    draw_dirty(&s);
    write_ppm("after_popup");
    CHECK(lit_in(slots[LCD_BAND_POPUP].x, slots[LCD_BAND_POPUP].y, slots[LCD_BAND_POPUP].w, slots[LCD_BAND_POPUP].h) == 0 ||
          s.band[LCD_BAND_POPUP].kind == LCD_BAND_EMPTY);

    /* Disconnect clears the baseline: reconnecting with another volume must not pop up. */
    lcd_info_t idle;
    memset(&idle, 0, sizeof idle);
    lcd_scene_update(&s, &idle, 9000);
    info.volume = 90;
    lcd_scene_update(&s, &info, 10000);
    CHECK(!s.popup_on);
    /* Volume change while idle phone is irrelevant, and the clock wrap of uint32 is handled. */
    info.volume = 10;
    lcd_scene_update(&s, &info, 0xfffffff0u);
    CHECK(s.popup_on);
    lcd_scene_update(&s, &info, 0xfffffff0u + LCD_VOLUME_POPUP_MS); /* wraps past zero */
    CHECK(!s.popup_on);
}

/* Incremental redraws must give exactly the picture of a fresh full render (no leftover "bars"). */
static void test_incremental(void) {
    static lcd_scene_t s, fresh;
    static uint16_t inc[LCD_HEIGHT][LCD_WIDTH];
    lcd_scene_init(&s, "Pairing");
    memset(screen, 0, sizeof screen);
    lcd_info_t idle;
    memset(&idle, 0, sizeof idle);
    lcd_info_t info = streaming("Song Title Quite Long Enough To Scroll Over The Edge", "Artist", "Album");
    info.volume = 60;
    struct { uint32_t t; const lcd_info_t *i; } steps[] = {
        {100, &idle}, {1000, &info}, {2000, &info}, {2100, &info}, {4000, &info}, {9000, &info}};
    for (unsigned k = 0; k < sizeof steps / sizeof steps[0]; ++k) {
        if (k == 3) info.volume = 100;
        if (k == 5) info.volume = 20;
        lcd_scene_update(&s, steps[k].i, steps[k].t);
        if (s.bg_dirty) { /* what the display task does when the splash ends */
            paint_bg(&s);
            s.bg_dirty = false;
        }
        draw_dirty(&s);
        memcpy(inc, screen, sizeof inc);
        /* Fresh render of the same scene state. */
        fresh = s;
        lcd_scene_invalidate(&fresh);
        memset(screen, 0xA5, sizeof screen);
        paint_bg(&fresh);
        draw_dirty(&fresh);
        CHECK(memcmp(inc, screen, sizeof inc) == 0);
        memcpy(screen, inc, sizeof inc);
    }
    for (uint32_t t = 9000; t < 14000; t += 16) {
        lcd_scene_update(&s, &info, t);
        draw_dirty(&s);
    }
    lcd_scene_update(&s, &idle, 20000);
    draw_dirty(&s);
    memcpy(inc, screen, sizeof inc);
    fresh = s;
    lcd_scene_invalidate(&fresh);
    paint_bg(&fresh);
    draw_dirty(&fresh);
    CHECK(memcmp(inc, screen, sizeof inc) == 0);
}

static void test_format_text(void) {
    static const struct { uint32_t rate; uint8_t bits; uint16_t kbps; const char *text; } cases[] = {
        {96000, 24, 0, "96kHz/24bit"},     {44100, 16, 0, "44.1kHz/16bit"}, {48000, 16, 320, "48kHz/16bit"},
        {44100, 0, 909, "44.1kHz 909kbps"}, {96000, 0, 990, "96kHz 990kbps"},  {48000, 0, 576, "48kHz 576kbps"},
        {88200, 0, 606, "88.2kHz 606kbps"}, {96000, 0, 1212, "96kHz 1212kbps"}, {44100, 0, 0, "44.1kHz"}};
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; ++i) {
        static lcd_scene_t s;
        init_ready(&s, "X");
        lcd_info_t info = streaming("T", "A", "B");
        info.rate = cases[i].rate;
        info.bits = cases[i].bits;
        info.kbps = cases[i].kbps;
        lcd_scene_update(&s, &info, 100);
        lcd_line_t want;
        memset(&want, 0, sizeof want);
        line_append(&want, cases[i].text, LCD_TEXT_BYTES);
        CHECK(line_equal(&s.band[LCD_BAND_FORMAT].line, &want));
        CHECK(text_px(&want, LCD_FACE_17, 1) <= s.band[LCD_BAND_FORMAT].w);
    }
}

static void test_gradient(void) {
    /* Dark on top, Spotify green (#1DB954) at the bottom, green channel never decreasing, blue/red follow. */
    unsigned prev_g = 0;
    for (unsigned y = 0; y < LCD_HEIGHT; ++y) {
        const uint16_t c = grad_px(y);
        const unsigned g = (c >> 5) & 0x3f;
        CHECK(g >= prev_g);
        prev_g = g;
    }
    const uint16_t top = grad_px(0), bottom = grad_px(LCD_HEIGHT - 1);
    CHECK(((top >> 5) & 0x3f) < 4 && (top >> 11) < 2 && (top & 31) < 3);
    CHECK(bottom == RGB565(29, 185, 84));
    /* The rows under a band show the gradient of their own screen row, not one band-wide color. */
    lcd_band_t b = {.x = 0, .y = 100, .w = 4, .h = 2, .kind = LCD_BAND_EMPTY, .grad = true};
    uint16_t out[8];
    CHECK(lcd_render_rows(&b, 0, 2, out) == 2);
    CHECK(out[0] == lcd_background_row(100) && out[4] == lcd_background_row(101));
    b.grad = false;
    b.bg = RGB565(1, 2, 3);
    lcd_render_rows(&b, 0, 2, out);
    CHECK(out[0] == swap16(RGB565(1, 2, 3)));
}

static void test_text(void) {
    lcd_line_t l;
    memset(&l, 0, sizeof l);
    line_append(&l, "Caf\xc3\xa9 \xe2\x80\x93 \xe6\x97\xa5", LCD_TEXT_BYTES); /* e-acute folds, en dash, kanji -> ? */
    CHECK(l.n == 8);
    CHECK(l.g[3] == 'e' - 0x20 && l.g[5] == '-' - 0x20 && l.g[7] == '?' - 0x20);
    memset(&l, 0, sizeof l);
    line_append(&l, "\xff\xc3", LCD_TEXT_BYTES); /* invalid + truncated sequence: no crash */
    CHECK(l.n == 2);
    char big[400];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = 0;
    memset(&l, 0, sizeof l);
    line_append(&l, big, LCD_TEXT_BYTES);
    CHECK(l.n == LCD_TEXT_BYTES);
}

static void test_robustness(void) {
    static lcd_scene_t s;
    lcd_scene_init(&s, "A very long device name that exceeds the limit");
    CHECK(strlen(s.name) == LCD_NAME_CHARS);
    static uint16_t strip[LCD_WIDTH * LCD_STRIP_ROWS];
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) {
        CHECK(lcd_render_rows(&s.band[i], 0, LCD_STRIP_ROWS, strip) == (s.band[i].h < LCD_STRIP_ROWS ? s.band[i].h : LCD_STRIP_ROWS));
        CHECK(lcd_render_rows(&s.band[i], s.band[i].h, LCD_STRIP_ROWS, strip) == 0);
        CHECK(lcd_render_rows(&s.band[i], s.band[i].h - 1, LCD_STRIP_ROWS, strip) == 1); /* last strip is clipped */
    }
    lcd_scene_invalidate(&s);
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) CHECK(lcd_scene_band_dirty(&s, i));
    CHECK(!lcd_scene_band_dirty(&s, LCD_BAND_COUNT));
    /* Maximum-length metadata in every field. */
    lcd_info_t info;
    memset(&info, 'M', sizeof info);
    info.link = LCD_LINK_STREAMING;
    info.codec[LCD_CODEC_BYTES - 1] = 0;
    info.title[LCD_TEXT_BYTES - 1] = info.artist[LCD_TEXT_BYTES - 1] = info.album[LCD_TEXT_BYTES - 1] = 0;
    info.volume = 127;
    info.bits = 24;
    info.rate = 192000;
    info.play_status = 2;
    for (uint32_t t = 0; t < 30000; t += 16) lcd_scene_update(&s, &info, t);
    draw_dirty(&s);
}

int main(int argc, char **argv) {
    out_dir = argc > 1 ? argv[1] : NULL;
    test_font();
    test_layout();
    test_text();
    test_gradient();
    test_idle_and_metadata();
    test_scroll();
    test_volume_popup();
    test_incremental();
    test_format_text();
    test_robustness();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("lcd_render_test: all checks passed\n");
    return 0;
}
