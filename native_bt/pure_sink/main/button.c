/* Buttons: see button.h. The ISR (installed without ESP_INTR_FLAG_IRAM, so it lives in flash and needs no IRAM_ATTR)
 * only sets a flag and notifies the owner. */
#include "button.h"

#include <stdatomic.h>

#include "board_pins.h"
#include "driver/gpio.h"

#define DEBOUNCE_MS 30u
#define CLICK_MAX_MS 1500u /* a press held longer than this is not a click */

enum { WAIT_RELEASE, RELEASED, PRESSED };

typedef struct {
    gpio_num_t pin;
    uint8_t max_clicks; /* 0: report BUTTON_SHORT at the press itself; else count up to this many clicks */
    bool long_press;    /* hold events (3 s, 10 s) */
    _Atomic bool changed;
    bool settling, long_fired, very_long_fired;
    uint8_t state, clicks;
    uint32_t settle_at, pressed_at, click_at;
} button_t;

static button_t buttons[BUTTON_COUNT] = {
    [BUTTON_BOOT] = {.pin = (gpio_num_t)PIN_BOOT_BUTTON, .max_clicks = 3, .long_press = true},
    [BUTTON_BOOT2] = {.pin = (gpio_num_t)PIN_BOOT_BUTTON_2, .max_clicks = 3, .long_press = true},
    [BUTTON_PLAY] = {.pin = (gpio_num_t)PIN_KEY_PLAY},
    [BUTTON_SKIP] = {.pin = (gpio_num_t)PIN_KEY_SKIP, .max_clicks = 2},
};
static TaskHandle_t owner;
static bool initialized;

static void edge(void *arg) {
    atomic_store_explicit(&((button_t *)arg)->changed, true, memory_order_release);
    BaseType_t wake = pdFALSE;
    vTaskNotifyGiveFromISR(owner, &wake);
    if (wake) portYIELD_FROM_ISR();
}
static bool due(uint32_t now, uint32_t at) { return (int32_t)(now - at) >= 0; }
static button_event_t clicks_event(unsigned n) { return n >= 3 ? BUTTON_TRIPLE : n == 2 ? BUTTON_DOUBLE : BUTTON_SHORT; }

bool button_init(TaskHandle_t task) {
    if (initialized || !task) return false;
    owner = task;
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        button_t *b = &buttons[i];
        gpio_config_t config = {.pin_bit_mask = 1ULL << b->pin,
                                .mode = GPIO_MODE_INPUT,
                                .pull_up_en = GPIO_PULLUP_ENABLE,
                                .pull_down_en = GPIO_PULLDOWN_DISABLE,
                                .intr_type = GPIO_INTR_ANYEDGE};
        if (gpio_config(&config) != ESP_OK || gpio_isr_handler_add(b->pin, edge, b) != ESP_OK) return false;
        b->state = WAIT_RELEASE; /* ignore a press that is already held at boot */
        atomic_store_explicit(&b->changed, true, memory_order_release);
    }
    initialized = true;
    return true;
}

button_event_t button_poll(button_id_t id, uint32_t now) {
    if (!initialized || id >= BUTTON_COUNT) return BUTTON_NONE;
    button_t *b = &buttons[id];
    if (atomic_exchange_explicit(&b->changed, false, memory_order_acq_rel)) {
        b->settling = true;
        b->settle_at = now + DEBOUNCE_MS;
    }
    button_event_t result = BUTTON_NONE;
    if (b->settling && due(now, b->settle_at)) {
        b->settling = false;
        const bool down = gpio_get_level(b->pin) == 0;
        if (!down) {
            if (b->state == PRESSED && b->max_clicks) {
                if (!b->long_fired && now - b->pressed_at < CLICK_MAX_MS) {
                    b->click_at = now;
                    if (++b->clicks >= b->max_clicks) { /* the most this button counts: no need to wait */
                        result = clicks_event(b->clicks);
                        b->clicks = 0;
                    }
                } else {
                    b->clicks = 0; /* a long press is no click */
                }
            }
            b->state = RELEASED;
        } else if (b->state == RELEASED) {
            b->state = PRESSED;
            b->pressed_at = now;
            b->long_fired = b->very_long_fired = false;
            if (!b->max_clicks) result = BUTTON_SHORT;
        }
    }
    if (b->long_press && b->state == PRESSED && !b->settling) {
        const uint32_t held = now - b->pressed_at;
        if (!b->long_fired && held >= BUTTON_LONG_MS) {
            b->long_fired = true;
            b->clicks = 0;
            result = BUTTON_LONG;
        } else if (b->long_fired && !b->very_long_fired && held >= BUTTON_VERY_LONG_MS) {
            b->very_long_fired = true;
            result = BUTTON_VERY_LONG;
        }
    }
    /* The series ended: no further click came in time. */
    if (b->clicks && b->state != PRESSED && !b->settling && due(now, b->click_at + BUTTON_CLICK_GAP_MS)) {
        result = clicks_event(b->clicks);
        b->clicks = 0;
    }
    return result;
}

uint32_t button_wait_ms(uint32_t now) {
    if (!initialized) return UINT32_MAX;
    uint32_t wait = UINT32_MAX;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        const button_t *b = &buttons[i];
        uint32_t at = 0;
        bool timed = false;
        if (atomic_load_explicit(&b->changed, memory_order_acquire)) return 0;
        if (b->settling) {
            at = b->settle_at;
            timed = true;
        } else if (b->clicks && b->state != PRESSED) {
            at = b->click_at + BUTTON_CLICK_GAP_MS;
            timed = true;
        } else if (b->long_press && b->state == PRESSED && !b->very_long_fired) {
            at = b->pressed_at + (b->long_fired ? BUTTON_VERY_LONG_MS : BUTTON_LONG_MS);
            timed = true;
        }
        if (timed) {
            const uint32_t w = due(now, at) ? 0 : at - now;
            if (w < wait) wait = w;
        }
    }
    return wait;
}
