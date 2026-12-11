// Battery gauge: polls the STC8's battery readings every 10 s and turns the voltage into a charge
// estimate for a single Li-ion cell.

#include "battery.h"

#include "board.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "battery";

#define POLL_MS 10000

static battery_t s_bat;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

// Resting voltage (mV) -> charge (%) for a Li-ion cell; linear between points.
static int percent_from_mv(int mv)
{
    static const struct { int mv, pct; } curve[] = {
        {3300, 0}, {3600, 8}, {3700, 22}, {3750, 35}, {3800, 48}, {3850, 58},
        {3900, 66}, {3950, 74}, {4000, 82}, {4100, 94}, {4180, 100},
    };
    const int n = sizeof(curve) / sizeof(curve[0]);
    if (mv <= curve[0].mv) return 0;
    if (mv >= curve[n - 1].mv) return 100;
    for (int i = 1; i < n; i++) {
        if (mv <= curve[i].mv) {
            return curve[i - 1].pct + (mv - curve[i - 1].mv) * (curve[i].pct - curve[i - 1].pct) / (curve[i].mv - curve[i - 1].mv);
        }
    }
    return 100;
}

static void task(void *arg)
{
    int logged = 0, avg_mv = 0;
    uint8_t last_state = 0xFF;
    for (;;) {
        board_battery_t b;
        esp_err_t err = board_battery(&b);
        if (err == ESP_ERR_NOT_FOUND) {
            vTaskDelete(NULL);   // no STC8 on this board
        }
        if (err == ESP_OK) {
            // Raw bytes for the first few readings and on any state change, to check the layout.
            if (logged < 3 || b.state != last_state) {
                logged++;
                last_state = b.state;
                ESP_LOGI(TAG, "raw %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x -> adc %lu mV, bat %lu mV, level %u, state %u, led %u",
                         b.raw[0], b.raw[1], b.raw[2], b.raw[3], b.raw[4], b.raw[5], b.raw[6], b.raw[7], b.raw[8], b.raw[9], b.raw[10],
                         (unsigned long)b.adc_mv, (unsigned long)b.bat_mv, b.level, b.state, b.led);
            }
            // Below ~2.5 V or above 4.5 V it isn't a connected cell (nothing plugged in reads ~0).
            bool present = b.bat_mv >= 2500 && b.bat_mv <= 4500;
            if (present) {
                avg_mv = avg_mv ? (avg_mv * 3 + (int)b.bat_mv) / 4 : (int)b.bat_mv;   // smooth load dips
            } else {
                avg_mv = 0;
            }
            battery_t v = {
                .present = present,
                .mv = avg_mv,
                // The STC8's own estimate (on the 10.1" it read 83% at 4.085 V while charging, where
                // a resting-voltage curve says ~92%); the curve is only a fallback.
                .percent = !present ? 0 : b.level <= 100 ? b.level : percent_from_mv(avg_mv),
                .charging = present && b.state == 1,
                .full = present && b.state == 2,
                .state = b.state,
            };
            taskENTER_CRITICAL(&s_mux);
            s_bat = v;
            taskEXIT_CRITICAL(&s_mux);
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

void battery_start(void)
{
    xTaskCreate(task, "battery", 3072, NULL, 2, NULL);
}

battery_t battery_get(void)
{
    taskENTER_CRITICAL(&s_mux);
    battery_t v = s_bat;
    taskEXIT_CRITICAL(&s_mux);
    return v;
}
