/* Buttons: see button.h. BOOT: short press (<1.5 s) = play/pause, double click = next track, hold 3 s = pairing mode.
 * The ISR (installed without ESP_INTR_FLAG_IRAM, so it lives in flash and needs no IRAM_ATTR) only sets a flag and
 * notifies the owner. */
#include "button.h"

#include <stdatomic.h>

#include "board_pins.h"
#include "driver/gpio.h"

#define DEBOUNCE_MS 30u
#define SHORT_MAX_MS 1500u
#define LONG_MS 3000u

enum { WAIT_RELEASE, RELEASED, PRESSED };

typedef struct {
    gpio_num_t pin;
    bool on_press; /* report BUTTON_SHORT at the press instead of the release; no long press, no double click */
    _Atomic bool changed;
    bool settling, long_fired, pending_click, second_click;
    uint8_t state;
    uint32_t settle_at, pressed_at, click_at;
} button_t;

static button_t buttons[BUTTON_COUNT] = {
    [BUTTON_BOOT] = {.pin = (gpio_num_t)PIN_BOOT_BUTTON},
    [BUTTON_PREV] = {.pin = (gpio_num_t)PIN_KEY_PREV, .on_press = true},
    [BUTTON_PLAY] = {.pin = (gpio_num_t)PIN_KEY_PLAY, .on_press = true},
    [BUTTON_NEXT] = {.pin = (gpio_num_t)PIN_KEY_NEXT, .on_press = true},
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
        bool down = gpio_get_level(b->pin) == 0;
        if (!down) {
            if (b->state == PRESSED && !b->on_press && !b->long_fired && now - b->pressed_at < SHORT_MAX_MS) {
                if (b->second_click) { /* second click of a double click */
                    b->pending_click = b->second_click = false;
                    result = BUTTON_DOUBLE;
                } else { /* first click: wait to see whether a second one follows */
                    b->pending_click = true;
                    b->click_at = now;
                }
            }
            else if (b->state == PRESSED && b->second_click) b->pending_click = false; /* long second press: no click */
            b->second_click = false;
            b->state = RELEASED;
        } else if (b->state == RELEASED) {
            b->state = PRESSED;
            b->pressed_at = now;
            b->long_fired = false;
            if (b->on_press) result = BUTTON_SHORT;
            else if (b->pending_click) b->second_click = true; /* within BUTTON_DOUBLE_MS: expiry below clears it */
        }
    }
    if (!b->on_press) {
        if (b->state == PRESSED && !b->settling && !b->long_fired && now - b->pressed_at >= LONG_MS) {
            b->long_fired = true;
            b->pending_click = b->second_click = false;
            result = BUTTON_LONG;
        }
        /* No second click came in time: it was a single click. */
        if (b->pending_click && b->state != PRESSED && !b->settling && due(now, b->click_at + BUTTON_DOUBLE_MS)) {
            b->pending_click = false;
            result = BUTTON_SHORT;
        }
    }
    return result;
}

uint32_t button_wait_ms(uint32_t now) {
    if (!initialized) return UINT32_MAX;
    uint32_t wait = UINT32_MAX;
    for (unsigned i = 0; i < BUTTON_COUNT; ++i) {
        const button_t *b = &buttons[i];
        uint32_t w = UINT32_MAX;
        if (atomic_load_explicit(&b->changed, memory_order_acquire)) return 0;
        if (b->settling) w = due(now, b->settle_at) ? 0 : b->settle_at - now;
        else if (b->pending_click && b->state != PRESSED) w = due(now, b->click_at + BUTTON_DOUBLE_MS) ? 0 : b->click_at + BUTTON_DOUBLE_MS - now;
        else if (b->state == PRESSED && !b->on_press && !b->long_fired) {
            uint32_t held = now - b->pressed_at;
            w = held >= LONG_MS ? 0 : LONG_MS - held;
        }
        if (w < wait) wait = w;
    }
    return wait;
}
