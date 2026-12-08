#ifndef PURE_SINK_BUTTON_H
#define PURE_SINK_BUTTON_H
/* Four active-low buttons: BOOT (GPIO0) and the previous / play / next keys on GPIO12/13/14. An edge interrupt only
 * wakes the host owner; debouncing and timing run in button_poll on the owner.
 *
 *   BUTTON_BOOT   short = BUTTON_SHORT, two short presses in a row = BUTTON_DOUBLE, hold 3 s = BUTTON_LONG.
 *                 A single click is reported BUTTON_DOUBLE_MS after the release (it has to wait and see if a second
 *                 click follows).
 *   BUTTON_PREV/PLAY/NEXT   BUTTON_SHORT the moment the press is debounced (no waiting, no double click). */
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef enum { BUTTON_NONE, BUTTON_SHORT, BUTTON_DOUBLE, BUTTON_LONG } button_event_t;
typedef enum { BUTTON_BOOT, BUTTON_PREV, BUTTON_PLAY, BUTTON_NEXT, BUTTON_COUNT } button_id_t;

#define BUTTON_DOUBLE_MS 350u /* the second click has to start within this long after the first release */

bool button_init(TaskHandle_t owner);
button_event_t button_poll(button_id_t id, uint32_t now_ms);
/* Time until any button needs button_poll again, UINT32_MAX if none does. */
uint32_t button_wait_ms(uint32_t now_ms);
#endif
