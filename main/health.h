#pragma once
// Freeze watchdog and a record of the last unexpected restart.
//
// The chip's own task watchdog only notices a task that hogs the CPU. If the display task gets
// stuck waiting (on a hung I2C bus, say), the screen just stops and nothing is logged. This
// watches the display task's heartbeat instead: after 30 s without one it saves what the task
// was doing and restarts the clock. Crashes and power dips are recorded at the next start too.

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

// What the display task is doing right now, if it's inside something that can block (I2C).
extern volatile const char *health_where;
#define HEALTH_ENTER(what) (health_where = (what))
#define HEALTH_LEAVE()     (health_where = NULL)

// Call once after nvs_flash_init: looks at why the chip restarted and logs the last record.
void health_boot(void);

// Call once the UI is running: starts the heartbeat and the watchdog.
void health_start(void);

// The last unexpected restart, if there was one: what happened, and when (0 if not known).
bool health_last(char *buf, size_t n, time_t *when);
