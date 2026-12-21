#pragma once

#include <stdbool.h>

#include "walk_core.h"

/* What the board drives from the detection state: the trigger GPIO and the RGB LED.
 * Replace or extend outputs_show() once the triggered hardware is chosen. */
void outputs_init(void);
/* The trigger is high only while walking and enabled; the LED shows the state. */
void outputs_show(walk_state_t state, bool wifi_connected, bool trigger_enabled);
bool outputs_trigger_active(void);
