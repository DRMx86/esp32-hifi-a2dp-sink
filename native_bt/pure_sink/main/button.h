#ifndef PURE_SINK_BUTTON_H
#define PURE_SINK_BUTTON_H
/* Four active-low buttons. An edge interrupt only wakes the host owner; debouncing and timing run in button_poll on
 * the owner.
 *
 *   BUTTON_BOOT, BUTTON_BOOT2   (GPIO0 and GPIO14, identical)
 *       1 click = BUTTON_SHORT, 2 clicks = BUTTON_DOUBLE, 3 clicks = BUTTON_TRIPLE,
 *       hold 3 s = BUTTON_LONG, keep holding to 10 s = BUTTON_VERY_LONG.
 *   BUTTON_SKIP     (GPIO17)  1 click = BUTTON_SHORT, 2 clicks = BUTTON_DOUBLE.
 *   BUTTON_PLAY     (GPIO16)  BUTTON_SHORT the moment the press is debounced (no waiting).
 *
 * A click series is reported BUTTON_CLICK_GAP_MS after its last release (the next click may still follow), except
 * that the highest count a button knows is reported at once. A press held longer than 1.5 s is not a click. */
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef enum { BUTTON_NONE, BUTTON_SHORT, BUTTON_DOUBLE, BUTTON_TRIPLE, BUTTON_LONG, BUTTON_VERY_LONG } button_event_t;
typedef enum { BUTTON_BOOT, BUTTON_BOOT2, BUTTON_PLAY, BUTTON_SKIP, BUTTON_COUNT } button_id_t;

#define BUTTON_CLICK_GAP_MS 350u /* the next click has to start within this long after the release */
#define BUTTON_LONG_MS 3000u
#define BUTTON_VERY_LONG_MS 10000u

bool button_init(TaskHandle_t owner);
button_event_t button_poll(button_id_t id, uint32_t now_ms);
/* Time until any button needs button_poll again, UINT32_MAX if none does. */
uint32_t button_wait_ms(uint32_t now_ms);
#endif
