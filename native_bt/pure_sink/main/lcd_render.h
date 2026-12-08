#ifndef PURE_SINK_LCD_RENDER_H
#define PURE_SINK_LCD_RENDER_H
/* Screen layout and text rendering for the 320x170 (landscape) RGB565 LCD. Pure C, no ESP-IDF or Bluetooth
 * dependency, so it also builds on a PC (see ../host_test/lcd_render_test.c).
 *
 * The screen is a set of fixed rectangles ("bands"). lcd_scene_update() decides what every band should show;
 * the display task then draws only the bands that changed, one strip of LCD_STRIP_ROWS rows at a time, so no
 * full frame buffer (108 KB) is needed on an ESP32 without PSRAM.
 *
 *   +--------------------------------------------------+
 *   | codec                                      volume |   corners: codec, volume,
 *   |                                                  |            sample rate/bits, play state
 *   |                  song title (3x)                 |
 *   |                  artist (2x)                     |   centered; each line scrolls if it is too wide
 *   |                  album (2x)                      |
 *   |                                                  |
 *   | 96k/24                                    Playing |
 *   +--------------------------------------------------+
 *
 * The background is a vertical gradient, dark on top, Spotify green (#1DB954) at the bottom. Without a phone the
 * screen shows the device name (large, centered) and, a few seconds later, "Pairing..." below it. For the first
 * LCD_SPLASH_MS after power-up a skull sits on plain black instead (no gradient).
 *
 * When the phone changes the volume the three metadata lines are replaced for LCD_VOLUME_POPUP_MS by
 * "Volume  25%" with a bar, then the metadata comes back.
 * 5x7 font, ASCII plus a few folded Latin-1 and punctuation characters; anything else shows as '?'. */
#include <stdbool.h>
#include <stdint.h>

#include "lcd_scroll.h"

#define LCD_WIDTH 320u
#define LCD_HEIGHT 170u
#define LCD_STRIP_ROWS 8u /* rows rendered and sent per SPI transfer: LCD_WIDTH * LCD_STRIP_ROWS * 2 bytes */
#define LCD_VOLUME_POPUP_MS 1500u
#ifndef LCD_PAIRING_DOT_MS
#define LCD_PAIRING_DOT_MS 400u /* the "Pairing..." dots add one every this long */
#endif
#ifndef LCD_SPLASH_MS
#define LCD_SPLASH_MS 2500u /* skull splash (black, no gradient) after power-up */
#endif
#ifndef LCD_PAIRING_DELAY_MS
#define LCD_PAIRING_DELAY_MS 3000u /* the "Pairing..." line shows up this long after the name, while no phone is connected */
#endif
#ifndef LCD_NOTICE_MS
#define LCD_NOTICE_MS 3000u /* "Paired devices erased" stays this long where "Pairing..." is */
#endif
#ifndef LCD_VOLUME_HIGH_PCT
#define LCD_VOLUME_HIGH_PCT 80u /* the popup bar turns red from this volume on */
#endif

#define LCD_TEXT_BYTES 96u /* same as SINK_AVRCP_TEXT_BYTES: title/artist/album arrive as UTF-8 */
#define LCD_CODEC_BYTES 16u
#define LCD_NAME_CHARS 24u

enum { LCD_LINK_IDLE = 0, LCD_LINK_CONNECTED, LCD_LINK_STREAMING };
#define LCD_PLAY_UNKNOWN 0xffu /* AVRCP play status not known (no AVRCP link yet) */

/* Everything the screen shows. Filled by the Bluetooth host owner, copied to the display task. */
typedef struct {
    uint8_t link;         /* LCD_LINK_* */
    uint8_t play_status;  /* AVRCP: 0 stopped, 1 playing, 2 paused, 3/4 seek, 0xff unknown */
    uint8_t volume;       /* AVRCP absolute volume 0..127 */
    uint8_t bits;         /* bit depth the codec really carries (16 or 24), 0 = not known / not shown (LDAC, aptX HD) */
    uint16_t kbps;        /* codec bitrate shown instead when bits is 0, 0 = not known yet */
    bool pairing;         /* pairing window open */
    uint8_t erase_count;  /* changes whenever the paired devices were erased: a notice shows for LCD_NOTICE_MS */
    uint32_t rate;        /* Hz of the running stream, 0 if none */
    char codec[LCD_CODEC_BYTES];
    char title[LCD_TEXT_BYTES], artist[LCD_TEXT_BYTES], album[LCD_TEXT_BYTES];
} lcd_info_t;

typedef struct {
    uint8_t g[LCD_TEXT_BYTES]; /* font glyph indices */
    uint8_t n;
} lcd_line_t;

enum { LCD_BAND_EMPTY = 0, LCD_BAND_TEXT, LCD_BAND_BAR, LCD_BAND_BITMAP };
enum { LCD_ALIGN_LEFT = 0, LCD_ALIGN_CENTER, LCD_ALIGN_RIGHT };
enum {
    LCD_BAND_CODEC,    /* top left */
    LCD_BAND_VOLUME,   /* top right */
    LCD_BAND_FORMAT,   /* bottom left: sample rate / bit depth */
    LCD_BAND_STATE,    /* bottom right: play / pause */
    LCD_BAND_TITLE,
    LCD_BAND_ARTIST,
    LCD_BAND_ALBUM,
    LCD_BAND_POPUP,    /* "Volume  25%" */
    LCD_BAND_POPUP_BAR,
    LCD_BAND_NAME,     /* no phone: the device name, large, centered */
    LCD_BAND_PAIRING,  /* no phone: "Pairing..." a little below, smaller and darker */
    LCD_BAND_SPLASH,   /* power-up picture */
    LCD_BAND_COUNT
};

typedef struct {
    uint16_t x, y, w, h; /* rectangle on the screen, pixels */
    uint16_t fg, bg;     /* RGB565 */
    uint8_t kind;        /* LCD_BAND_* */
    uint8_t face;        /* LCD_FACE_* (lcd_font.h) */
    uint8_t scale;       /* integer magnification of the face */
    uint8_t align;       /* LCD_ALIGN_*, for text that fits */
    uint8_t pct;         /* bar fill, 0..100 */
    bool grad;           /* background is the screen gradient (else bg) */
    const uint8_t *bits; /* LCD_BAND_BITMAP: 1 bpp XBM, drawn centered at 'scale' */
    uint8_t bits_w, bits_h;
    bool scroll;         /* this band may scroll when its text is wider than the box */
    unsigned offset;     /* current scroll offset in pixels (0 if the text fits) */
    lcd_line_t line;
} lcd_band_t;

typedef struct {
    lcd_band_t band[LCD_BAND_COUNT];  /* what the screen should show */
    lcd_band_t drawn[LCD_BAND_COUNT]; /* what was last drawn */
    bool drawn_valid[LCD_BAND_COUNT];
    char name[LCD_NAME_CHARS + 1];
    lcd_scroll_t scroll; /* turn-taking of the scrolling lines, see lcd_scroll.h */
    bool scroll_reset;   /* the text of a scrolling line changed: start the scroll over */
    bool popup_on, vol_valid;
    bool idle;           /* no phone: the pairing dots are counting */
    bool started, splash;     /* splash: skull on black until splash_until_ms */
    bool gradient;       /* the screen background is the gradient (everything but the splash) */
    bool bg_dirty;       /* the background changed: the display task repaints it, then draws all bands */
    bool idle_timing, notice_on, erase_seen;
    uint8_t last_erase_count;
    uint32_t notice_until_ms;
    uint32_t splash_until_ms, idle_since_ms;
    uint8_t last_volume;
    uint32_t popup_until_ms;
} lcd_scene_t;

void lcd_scene_init(lcd_scene_t *scene, const char *device_name);
/* Apply new info at time now_ms (call it every frame: it also advances scrolling and the volume popup).
 * Returns true if at least one band needs to be redrawn. */
bool lcd_scene_update(lcd_scene_t *scene, const lcd_info_t *info, uint32_t now_ms);
bool lcd_scene_band_dirty(const lcd_scene_t *scene, unsigned band);
/* The next band to draw, or LCD_BAND_COUNT when the screen is up to date. Cleared bands come first: they blank a
 * rectangle that can overlap a neighbour (the volume popup sits over the artist line), so what is drawn on top
 * of it must come after. Draw the band, then lcd_scene_band_done(). */
unsigned lcd_scene_next_dirty(const lcd_scene_t *scene);
/* Record that the band was drawn as it is now. */
void lcd_scene_band_done(lcd_scene_t *scene, unsigned band);
/* Force every band to be redrawn (after the panel was re-initialized). */
void lcd_scene_invalidate(lcd_scene_t *scene);
/* True while the screen changes by itself (scrolling text, running popup) and needs redraws at frame rate. */
bool lcd_scene_animating(const lcd_scene_t *scene);

/* The gradient background of screen row y (dark at the top, Spotify green at the bottom), RGB565 byte-swapped for the
 * panel like lcd_render_rows output. */
uint16_t lcd_background_row(unsigned y);

/* Render rows [row0, row0 + rows) of a band into out (band.w * rows pixels, RGB565 already byte-swapped for the
 * panel's big-endian SPI format). rows is clipped to the band height; returns the number of rows rendered. */
unsigned lcd_render_rows(const lcd_band_t *band, unsigned row0, unsigned rows, uint16_t *out);
#endif
