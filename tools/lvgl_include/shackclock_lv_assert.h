#pragma once
// Included by LVGL's lv_assert.h (via CONFIG_LV_ASSERT_HANDLER_INCLUDE) after its default handler,
// "while(1);", has been defined. That default silently freezes the screen; abort instead so the
// panic handler prints a backtrace and the board restarts.
#include <stdlib.h>
#undef LV_ASSERT_HANDLER
#define LV_ASSERT_HANDLER abort();
