/* ST7789 driver and display task: see lcd_display.h. Layout and text are in lcd_render.c. */
#include "lcd_display.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/esp_clk.h"
#include "esp_private/periph_ctrl.h"
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "hal/spi_hal.h"
#include "hal/spi_ll.h"
#include "lcd_scroll.h"
#include "soc/spi_periph.h"

/* The LCD is driven through ESP-IDF's SPI HAL (the layer under the spi_master driver) with the CPU filling the 64 byte
 * FIFO, not through the spi_master driver itself: that driver puts about 2 KB of ISR code into IRAM, and this
 * firmware's IRAM is full to the last bytes (LHDC decoder, Bluetooth controller, IRAM-safe I2S). The HAL code runs
 * from flash. A 5 KB strip takes about 1.5 ms of CPU, spent in the low-priority display task. */
#define LCD_HOST SPI3_HOST /* VSPI */
#define STRIP_BYTES (LCD_WIDTH * LCD_STRIP_ROWS * 2u)
#define FIFO_BYTES 64u
#define POLL_MS 250u      /* otherwise the task only wakes for new info (and to time the idle power-off) */
#define REFRESH_MS 30000u /* redraw everything now and then so an SPI glitch cannot leave garbage on screen */

static const char *TAG = "lcd";

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static lcd_info_t pending; /* written by publish(), read by the task; both under 'lock' */
static uint32_t pending_rev;
static TaskHandle_t task;
static char device_name[LCD_NAME_CHARS + 1];

static spi_hal_context_t hal;
static spi_hal_dev_config_t hal_dev;
static uint16_t strip[LCD_WIDTH * LCD_STRIP_ROWS];

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* ------------------------------------------------------------------ ST7789 */
static inline void cs(int level) { gpio_set_level(PIN_LCD_CS, level); }
static inline void dc(int level) { gpio_set_level(PIN_LCD_DC, level); }

/* Send n bytes (any n) with chip select and DC as they are now. */
static void spi_send(const uint8_t *data, size_t n) {
    bool configured_for_full = false;
    while (n) {
        const size_t k = n < FIFO_BYTES ? n : FIFO_BYTES;
        spi_hal_trans_config_t t = {
            .tx_bitlen = (int)(k * 8u),
            .send_buffer = (uint8_t *)data,
            .line_mode = {.cmd_lines = 1, .addr_lines = 1, .data_lines = 1},
        };
        /* The length registers stay as they are while consecutive chunks have the same size. */
        if (k != FIFO_BYTES || !configured_for_full) {
            spi_hal_setup_trans(&hal, &hal_dev, &t);
            configured_for_full = k == FIFO_BYTES;
        }
        spi_hal_push_tx_buffer(&hal, &t);
        spi_hal_enable_data_line(hal.hw, true, false);
        spi_ll_clear_int_stat(hal.hw); /* spi_hal_init leaves the "done" flag set */
        spi_hal_user_start(&hal);
        while (!spi_hal_usr_is_done(&hal)) {
        }
        data += k;
        n -= k;
    }
}

/* One command with its parameters. */
static void write_cmd(uint8_t cmd, const uint8_t *data, size_t n) {
    cs(0);
    dc(0);
    spi_send(&cmd, 1);
    if (n) {
        dc(1);
        spi_send(data, n);
    }
    cs(1);
}

static void set_window(unsigned x, unsigned y, unsigned w, unsigned h) {
    const unsigned y0 = y + LCD_Y_OFFSET, x1 = x + w - 1u, y1 = y0 + h - 1u;
    const uint8_t ca[4] = {(uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(x1 >> 8), (uint8_t)x1};
    const uint8_t ra[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
    write_cmd(0x2A, ca, 4);
    write_cmd(0x2B, ra, 4);
}

/* Stream rows of an already rendered strip into the open RAM write. */
static void stream(const uint16_t *px, size_t pixels) { spi_send((const uint8_t *)px, pixels * 2u); }

/* Draw one band (only its rows) strip by strip. */
static void draw_band(const lcd_band_t *b) {
    set_window(b->x, b->y, b->w, b->h);
    cs(0);
    dc(0);
    const uint8_t ramwr = 0x2C;
    spi_send(&ramwr, 1);
    dc(1);
    for (unsigned row = 0; row < b->h; row += LCD_STRIP_ROWS) {
        const unsigned n = lcd_render_rows(b, row, LCD_STRIP_ROWS, strip);
        if (!n) break;
        stream(strip, (size_t)b->w * n);
    }
    cs(1);
}

/* Paint the whole screen: black, or the gradient background (the gaps between bands are never redrawn). */
static void fill_background(bool gradient) {
    set_window(0, 0, LCD_WIDTH, LCD_HEIGHT);
    cs(0);
    dc(0);
    const uint8_t ramwr = 0x2C;
    spi_send(&ramwr, 1);
    dc(1);
    for (unsigned row = 0; row < LCD_HEIGHT; row += LCD_STRIP_ROWS) {
        const unsigned n = row + LCD_STRIP_ROWS <= LCD_HEIGHT ? LCD_STRIP_ROWS : LCD_HEIGHT - row;
        for (unsigned r = 0; r < n; ++r) {
            const uint16_t c = gradient ? lcd_background_row(row + r) : 0;
            for (unsigned x = 0; x < LCD_WIDTH; ++x) strip[r * LCD_WIDTH + x] = c;
        }
        stream(strip, (size_t)LCD_WIDTH * n);
    }
    cs(1);
}
static void clear_screen(void) { fill_background(false); }

static void delay_ms(unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

/* Backlight by LEDC PWM (the pin is handed over to it in hardware_init). */
#define BL_RES_BITS 8
#define BL_MAX ((1u << BL_RES_BITS) - 1u)
static const uint8_t brightness_pct[] = {LCD_BRIGHTNESS_PCT_1, LCD_BRIGHTNESS_PCT_2, LCD_BRIGHTNESS_PCT_3};
static _Atomic uint8_t brightness_level = 1; /* medium (the second level) until a stored level says otherwise */
static bool backlight_ready;
#define BRIGHTNESS_LEVELS ((unsigned)(sizeof brightness_pct / sizeof brightness_pct[0]))
#define DIM_DEBOUNCE_MS 30u
#define DIM_REPEAT_MS 250u
#define DIM_SAVE_DELAY_MS 2000u /* the level is stored this long after the last press (NVS "lcd"/"bright") */
static _Atomic bool dim_edge;
static nvs_handle_t dim_nvs;

static void dim_isr(void *unused) {
    (void)unused;
    atomic_store(&dim_edge, true);
    BaseType_t wake = pdFALSE;
    if (task) vTaskNotifyGiveFromISR(task, &wake);
    if (wake) portYIELD_FROM_ISR();
}

static void dim_load(void) {
    if (nvs_open("lcd", NVS_READWRITE, &dim_nvs) != ESP_OK) {
        dim_nvs = 0;
        return;
    }
    uint8_t v = 0;
    if (nvs_get_u8(dim_nvs, "bright", &v) == ESP_OK && v < BRIGHTNESS_LEVELS) atomic_store(&brightness_level, v);
}

static void dim_save(uint8_t level) {
    if (!dim_nvs) return;
    if (nvs_set_u8(dim_nvs, "bright", level) == ESP_OK) (void)nvs_commit(dim_nvs);
}

static void backlight_apply(bool on, unsigned level) {
    if (!backlight_ready) return;
    unsigned pct = brightness_pct[level % (sizeof brightness_pct / sizeof brightness_pct[0])];
    unsigned duty = on ? (BL_MAX * pct + 50u) / 100u : 0u;
    (void)ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    (void)ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}
static void backlight(bool on) { backlight_apply(on, atomic_load(&brightness_level)); }

static void panel_init(void) {
    /* Landscape: MV swaps rows and columns. 0x60 = MV|MX, 0xA0 = MV|MY is the same picture rotated by 180 degrees. */
    const uint8_t madctl = (uint8_t)((LCD_FLIP ? 0xA0 : 0x60) | (LCD_BGR ? 0x08 : 0x00));
    gpio_set_level(PIN_LCD_RST, 0);
    delay_ms(20);
    gpio_set_level(PIN_LCD_RST, 1);
    delay_ms(120);
    write_cmd(0x01, NULL, 0); /* software reset */
    delay_ms(150);
    write_cmd(0x11, NULL, 0); /* sleep out */
    delay_ms(120);
    /* Register values of the usual 1.9" 170x320 ST7789V init sequence. */
#define CMD(c, ...)                                  \
    do {                                             \
        const uint8_t d_[] = {__VA_ARGS__};          \
        write_cmd((c), d_, sizeof d_);               \
    } while (0)
    CMD(0x3A, 0x55);                         /* 16 bit per pixel */
    CMD(0x36, madctl);                       /* orientation, color order */
    CMD(0xB2, 0x0C, 0x0C, 0x00, 0x33, 0x33); /* porch */
    CMD(0xB7, 0x35);                         /* gate control */
    CMD(0xBB, 0x1F);                         /* VCOM */
    CMD(0xC0, 0x2C);                         /* LCM control */
    CMD(0xC2, 0x01);                         /* VDV and VRH from the command */
    CMD(0xC3, 0x12);                         /* VRH */
    CMD(0xC4, 0x20);                         /* VDV */
    CMD(0xC6, 0x0F);                         /* frame rate: 60 Hz */
    CMD(0xD0, 0xA4, 0xA1);                   /* power control */
    CMD(0xE0, 0xD0, 0x08, 0x11, 0x08, 0x0C, 0x15, 0x39, 0x33, 0x50, 0x36, 0x13, 0x14, 0x29, 0x2D); /* gamma + */
    CMD(0xE1, 0xD0, 0x08, 0x10, 0x08, 0x06, 0x06, 0x39, 0x44, 0x51, 0x0B, 0x16, 0x14, 0x2F, 0x31); /* gamma - */
#undef CMD
    write_cmd(LCD_INVERT ? 0x21 : 0x20, NULL, 0);
    write_cmd(0x13, NULL, 0); /* normal display mode */
    clear_screen();
    write_cmd(0x29, NULL, 0); /* display on */
}

static bool hardware_init(void) {
    const gpio_config_t io = {
        .pin_bit_mask = PIN_BIT(PIN_LCD_CS) | PIN_BIT(PIN_LCD_DC) | PIN_BIT(PIN_LCD_RST) | PIN_BIT(PIN_LCD_BLK),
        .mode = GPIO_MODE_OUTPUT,
    };
    if (gpio_config(&io) != ESP_OK) return false;
    cs(1);
    dc(0);
    gpio_set_level(PIN_LCD_RST, 1);
    const ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                       .duty_resolution = (ledc_timer_bit_t)BL_RES_BITS,
                                       .timer_num = LEDC_TIMER_0,
                                       .freq_hz = 5000,
                                       .clk_cfg = LEDC_AUTO_CLK};
    const ledc_channel_config_t channel = {.gpio_num = PIN_LCD_BLK,
                                           .speed_mode = LEDC_LOW_SPEED_MODE,
                                           .channel = LEDC_CHANNEL_0,
                                           .timer_sel = LEDC_TIMER_0,
                                           .duty = 0};
    if (ledc_timer_config(&timer) != ESP_OK || ledc_channel_config(&channel) != ESP_OK) return false;
    backlight_ready = true;
    dim_load(); /* the stored level, before the backlight comes on */
    const gpio_config_t dim_io = {.pin_bit_mask = PIN_BIT(PIN_DIM_BUTTON),
                                  .mode = GPIO_MODE_INPUT,
                                  .pull_up_en = GPIO_PULLUP_ENABLE,
                                  .intr_type = GPIO_INTR_NEGEDGE};
    if (gpio_config(&dim_io) == ESP_OK) {
        const esp_err_t e = gpio_install_isr_service(0);
        if (e == ESP_OK || e == ESP_ERR_INVALID_STATE) (void)gpio_isr_handler_add(PIN_DIM_BUTTON, dim_isr, NULL);
    }
    backlight(false); /* stays dark until the first picture is in RAM */

    /* SPI3 as a write-only master: SCLK and MOSI through the GPIO matrix, CS/DC by hand. */
    PERIPH_RCC_ATOMIC() {
        spi_ll_enable_bus_clock(LCD_HOST, true);
        spi_ll_reset_register(LCD_HOST);
    }
    spi_hal_init(&hal, LCD_HOST);
    spi_ll_disable_int(hal.hw); /* polled; no interrupt is allocated */
    const spi_hal_timing_param_t timing = {
        .half_duplex = 1,
        .no_compensate = 1,
        .clk_src_hz = (uint32_t)esp_clk_apb_freq(),
        .expected_freq = LCD_SPI_HZ,
        .duty_cycle = 128,
        .use_gpio = true,
    };
    spi_hal_timing_conf_t conf;
    if (spi_hal_cal_clock_conf(&timing, &conf) != ESP_OK) {
        ESP_LOGW(TAG, "SPI clock %d Hz not possible: display disabled", (int)LCD_SPI_HZ);
        return false;
    }
    conf.clock_source = SPI_CLK_SRC_DEFAULT;
    conf.source_pre_div = 1;
    conf.source_real_freq = timing.clk_src_hz;
    conf.rx_sample_point = SPI_SAMPLING_POINT_PHASE_0;
    memset(&hal_dev, 0, sizeof hal_dev);
    hal_dev.mode = 0;
    hal_dev.cs_setup = 0;
    hal_dev.cs_hold = 1;
    hal_dev.cs_pin_id = 0; /* hardware CS0 is not routed to a pin */
    hal_dev.timing_conf = conf;
    hal_dev.half_duplex = 1;
    hal_dev.no_compensate = 1;
    spi_hal_setup_device(&hal, &hal_dev);
    ESP_LOGI(TAG, "SPI%d at %d Hz", (int)LCD_HOST + 1, conf.real_freq);

    const spi_signal_conn_t *sig = &spi_periph_signal[LCD_HOST];
    esp_rom_gpio_pad_select_gpio(PIN_LCD_MOSI);
    esp_rom_gpio_pad_select_gpio(PIN_LCD_SCLK);
    gpio_set_direction(PIN_LCD_MOSI, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_LCD_SCLK, GPIO_MODE_OUTPUT);
    esp_rom_gpio_connect_out_signal(PIN_LCD_MOSI, sig->spid_out, false, false);
    esp_rom_gpio_connect_out_signal(PIN_LCD_SCLK, sig->spiclk_out, false, false);
    return true;
}

/* ------------------------------------------------------------------- task */
static void display_task(void *unused) {
    (void)unused;
    static lcd_scene_t scene;
    static lcd_info_t info;
    uint32_t seen_rev = 0, idle_since = 0, last_full = 0;
    bool ready = false, on = false, idle_timing = false;
    uint8_t shown_level = 0;
    uint32_t dim_check_at = 0, dim_last = 0, dim_save_at = 0;
    bool dim_pending = false, dim_save_pending = false;

    lcd_scene_init(&scene, device_name);
    info.play_status = LCD_PLAY_UNKNOWN;
    if (!hardware_init()) {
        /* Park instead of deleting: publish() and the stack-usage log still hold this task's handle. */
        for (;;) (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }

    for (;;) {
        uint32_t now = now_ms();
        if (!ready) {
            panel_init();
            ESP_LOGI(TAG, "ST7789 %ux%u (MOSI %d SCLK %d CS %d DC %d RST %d BLK %d)", (unsigned)LCD_WIDTH,
                     (unsigned)LCD_HEIGHT, PIN_LCD_MOSI, PIN_LCD_SCLK, PIN_LCD_CS, PIN_LCD_DC, PIN_LCD_RST, PIN_LCD_BLK);
            lcd_scene_invalidate(&scene);
            fill_background(scene.gradient); /* after a panel re-init the picture is gone; the scene mode decides the fill */
            ready = true;
            on = false; /* the backlight comes on below, after the first frame is drawn */
            last_full = now;
            idle_timing = false;
        }

        portENTER_CRITICAL(&lock);
        if (pending_rev != seen_rev) {
            info = pending;
            seen_rev = pending_rev;
        }
        portEXIT_CRITICAL(&lock);

        /* Brightness button: debounced press steps the level; the level is stored a little after the last press. */
        if (atomic_exchange(&dim_edge, false)) {
            dim_pending = true;
            dim_check_at = now + DIM_DEBOUNCE_MS;
        }
        if (dim_pending && (int32_t)(now - dim_check_at) >= 0) {
            dim_pending = false;
            if (gpio_get_level(PIN_DIM_BUTTON) == 0 && (dim_last == 0 || now - dim_last >= DIM_REPEAT_MS)) {
                dim_last = now ? now : 1u;
                atomic_store(&brightness_level, (uint8_t)((atomic_load(&brightness_level) + 1u) % BRIGHTNESS_LEVELS));
                dim_save_pending = true;
                dim_save_at = now + DIM_SAVE_DELAY_MS;
            }
        }
        if (dim_save_pending && (int32_t)(now - dim_save_at) >= 0) {
            dim_save_pending = false;
            dim_save((uint8_t)atomic_load(&brightness_level));
        }

        /* Backlight off after a long time without a phone, back on as soon as there is one. */
        const bool idle = info.link == LCD_LINK_IDLE && !info.pairing;
        if (!idle) {
            idle_timing = false;
        } else if (!idle_timing) {
            idle_timing = true;
            idle_since = now;
        }
        const bool want_on = !(LCD_IDLE_OFF_MS && idle && now - idle_since >= LCD_IDLE_OFF_MS);

        if (want_on) {
            if (now - last_full >= REFRESH_MS) {
                lcd_scene_invalidate(&scene);
                last_full = now;
            }
            lcd_scene_update(&scene, &info, now);
            if (scene.bg_dirty) { /* splash -> gradient: repaint the background, then every band (already invalidated) */
                fill_background(scene.gradient);
                scene.bg_dirty = false;
            }
            for (unsigned i; (i = lcd_scene_next_dirty(&scene)) < LCD_BAND_COUNT;) {
                draw_band(&scene.band[i]);
                lcd_scene_band_done(&scene, i);
            }
        }
        if (want_on != on) {
            write_cmd(want_on ? 0x29 : 0x28, NULL, 0); /* display on / off */
            backlight(want_on);
            on = want_on;
            shown_level = atomic_load(&brightness_level);
        } else if (on && shown_level != atomic_load(&brightness_level)) {
            shown_level = atomic_load(&brightness_level);
            backlight(true);
            ESP_LOGI(TAG, "brightness %u%%", (unsigned)brightness_pct[shown_level % (sizeof brightness_pct / sizeof brightness_pct[0])]);
        }
        if (want_on && lcd_scene_animating(&scene)) {
            /* A plain delay, not a notification wait: the display must always leave the CPU to the idle task. */
            vTaskDelay(pdMS_TO_TICKS(LCD_SCROLL_FRAME_MS));
        } else {
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(dim_pending || dim_save_pending ? 10u : POLL_MS));
        }
    }
}

bool lcd_display_init(const char *name) {
    if (task) return true;
    snprintf(device_name, sizeof device_name, "%s", name ? name : "");
    if (xTaskCreatePinnedToCore(display_task, "lcd", LCD_TASK_STACK, NULL, LCD_TASK_PRIORITY, &task, LCD_TASK_CORE) !=
        pdPASS) {
        task = NULL;
        return false;
    }
    return true;
}

void lcd_display_publish(const lcd_info_t *info) {
    if (!task || !info) return;
    portENTER_CRITICAL(&lock);
    pending = *info;
    ++pending_rev;
    portEXIT_CRITICAL(&lock);
    xTaskNotifyGive(task);
}

TaskHandle_t lcd_display_task(void) { return task; }
