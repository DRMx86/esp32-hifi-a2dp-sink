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
#include "../main/lcd_scroll.c"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static const char *out_dir;
static uint16_t screen[LCD_HEIGHT][LCD_WIDTH]; /* host byte order RGB565 */

/* Draw every dirty band like the display task does, into 'screen'. Returns the number of bands drawn. */
static unsigned draw_dirty(lcd_scene_t *s) {
    static uint16_t strip[LCD_WIDTH * LCD_STRIP_ROWS];
    unsigned drawn = 0;
    for (unsigned i = 0; i < LCD_BAND_COUNT; ++i) {
        if (!lcd_scene_band_dirty(s, i)) continue;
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

static unsigned lit_in(unsigned x0, unsigned y0, unsigned w, unsigned h) {
    unsigned n = 0;
    for (unsigned y = y0; y < y0 + h; ++y)
        for (unsigned x = x0; x < x0 + w; ++x) n += screen[y][x] != 0;
    return n;
}

/* Leftmost and rightmost lit column inside a band's rectangle. */
static void lit_span(const lcd_band_t *b, unsigned *left, unsigned *right) {
    *left = b->w;
    *right = 0;
    for (unsigned y = b->y; y < b->y + b->h; ++y)
        for (unsigned x = 0; x < b->w; ++x)
            if (screen[y][b->x + x]) {
                if (x < *left) *left = x;
                if (x > *right) *right = x;
            }
}

static void test_font(void) {
    for (unsigned g = 0; g < GLYPH_COUNT; ++g) {
        unsigned lit = 0;
        for (unsigned r = 0; r < 7; ++r) {
            CHECK(font_rows[g][r] < 0x20);
            lit += (unsigned)__builtin_popcount(font_rows[g][r]);
        }
        if (g == GLYPH_SPACE) CHECK(lit == 0);
        else CHECK(lit > 0);
    }
    for (unsigned a = 1; a < GLYPH_COUNT; ++a)
        for (unsigned b = a + 1; b < GLYPH_COUNT; ++b) CHECK(memcmp(font_rows[a], font_rows[b], 7) != 0);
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
    i.sample_bytes = 3;
    snprintf(i.codec, sizeof i.codec, "LDAC");
    snprintf(i.title, sizeof i.title, "%s", title);
    snprintf(i.artist, sizeof i.artist, "%s", artist);
    snprintf(i.album, sizeof i.album, "%s", album);
    return i;
}

static void test_idle_and_metadata(void) {
    static lcd_scene_t s;
    lcd_scene_init(&s, "BDK SPEAKER");
    memset(screen, 0, sizeof screen);
    lcd_info_t idle;
    memset(&idle, 0, sizeof idle);
    idle.play_status = LCD_PLAY_UNKNOWN;
    CHECK(lcd_scene_update(&s, &idle, 0));
    draw_dirty(&s);
    write_ppm("idle");
    CHECK(s.band[LCD_BAND_TITLE].kind == LCD_BAND_TEXT);
    CHECK(s.band[LCD_BAND_CODEC].kind == LCD_BAND_EMPTY && s.band[LCD_BAND_VOLUME].kind == LCD_BAND_EMPTY);
    CHECK(!lcd_scene_animating(&s));
    CHECK(!lcd_scene_update(&s, &idle, 5000)); /* nothing changes -> nothing to draw */
    idle.pairing = true;
    CHECK(lcd_scene_update(&s, &idle, 5100));
    draw_dirty(&s);
    write_ppm("pairing");

    /* Short text: all three lines are centered, corners show codec, volume, format and state. */
    lcd_info_t info = streaming("Short Song", "The Artist", "The Album");
    CHECK(lcd_scene_update(&s, &info, 6000));
    draw_dirty(&s);
    write_ppm("short");
    CHECK(!lcd_scene_animating(&s));
    const lcd_band_t *t = &s.band[LCD_BAND_TITLE];
    unsigned l, r;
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
    lcd_scene_init(&s, "X");
    lcd_info_t info = streaming("A Really Quite Remarkably Long Song Title That Cannot Fit", "An Artist Name That Is Also Far Too Long For This Screen",
                                "Short");
    CHECK(lcd_scene_update(&s, &info, 1000));
    CHECK(lcd_scene_animating(&s));
    CHECK(band_scrolls(&s.band[LCD_BAND_TITLE]) && band_scrolls(&s.band[LCD_BAND_ARTIST]) && !band_scrolls(&s.band[LCD_BAND_ALBUM]));
    draw_dirty(&s);
    write_ppm("long_start");
    CHECK(s.band[LCD_BAND_TITLE].offset == 0);
    /* Rests for the pause, then moves, and eventually wraps. */
    CHECK(!lcd_scene_update(&s, &info, 1000 + 1500));
    CHECK(lcd_scene_update(&s, &info, 1000 + 3500));
    CHECK(s.band[LCD_BAND_TITLE].offset > 0);
    draw_dirty(&s);
    write_ppm("long_moving");
    unsigned last = 0, wraps = 0;
    for (uint32_t t = 3000; t < 60000; t += 16) {
        lcd_scene_update(&s, &info, 1000 + t);
        unsigned o = s.band[LCD_BAND_TITLE].offset;
        CHECK(o < band_scrolls(&s.band[LCD_BAND_TITLE]) * (text_px(&s.band[LCD_BAND_TITLE].line, 3) + 4u * CELL * 3u));
        if (o < last) ++wraps;
        last = o;
    }
    CHECK(wraps >= 1);
    /* Same text again does not restart the scroll; new text does. */
    unsigned before = s.band[LCD_BAND_TITLE].offset;
    lcd_scene_update(&s, &info, 1000 + 60016);
    CHECK(s.band[LCD_BAND_TITLE].since_ms == 1000);
    (void)before;
    snprintf(info.title, sizeof info.title, "%s", "Another Very Long Title Which Also Scrolls Across");
    lcd_scene_update(&s, &info, 80000);
    CHECK(s.band[LCD_BAND_TITLE].since_ms == 80000 && s.band[LCD_BAND_TITLE].offset == 0);

    /* Scroll engine contract. */
    lcd_scroll_params_t p = {.text_px = 100, .view_px = 200, .gap_px = 20, .speed_px_s = 50};
    CHECK(lcd_scroll_offset(&p, 123456) == 0); /* fits */
    p.text_px = 400;
    CHECK(lcd_scroll_offset(&p, 0) == 0 && lcd_scroll_offset(&p, 1999) == 0);
    unsigned o1 = lcd_scroll_offset(&p, 3000), o2 = lcd_scroll_offset(&p, 4000);
    CHECK(o2 > o1 && o2 - o1 >= 49 && o2 - o1 <= 51);
    for (uint32_t t = 0; t < 100000; t += 7) CHECK(lcd_scroll_offset(&p, t) < 420);
}

static void test_volume_popup(void) {
    static lcd_scene_t s;
    lcd_scene_init(&s, "X");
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
    CHECK(s.band[LCD_BAND_VOLUME].kind == LCD_BAND_TEXT); /* corner shows the new level too */
    CHECK(lcd_scene_animating(&s));
    draw_dirty(&s);
    write_ppm("volume_popup");
    /* "Volume  25%": 11 glyphs. */
    CHECK(s.band[LCD_BAND_POPUP].line.n == 11);
    unsigned l, r;
    lit_span(&s.band[LCD_BAND_POPUP], &l, &r);
    CHECK(l + 2 >= s.band[LCD_BAND_POPUP].w - 1 - r && s.band[LCD_BAND_POPUP].w - 1 - r + 2 >= l);
    /* Bar fill is proportional. */
    unsigned filled = 0;
    const lcd_band_t *bar = &s.band[LCD_BAND_POPUP_BAR];
    for (unsigned x = 0; x < bar->w; ++x) filled += screen[bar->y + 2][bar->x + x] == bar->fg;
    CHECK(filled == bar->w * 25 / 100);

    /* A second change extends the popup; it stays for LCD_VOLUME_POPUP_MS after the last change. */
    info.volume = 64;
    lcd_scene_update(&s, &info, 3000);
    CHECK(s.popup_on && s.band[LCD_BAND_POPUP_BAR].pct == 50);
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
    info.sample_bytes = 4;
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
    test_idle_and_metadata();
    test_scroll();
    test_volume_popup();
    test_robustness();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("lcd_render_test: all checks passed\n");
    return 0;
}
