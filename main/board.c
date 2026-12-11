#include "board.h"

#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "health.h"
#include "sdkconfig.h"

static const char *TAG = "board";

#define I2C_PORT     0
#define I2C_SDA_GPIO 45
#define I2C_SCL_GPIO 46

// The STC8 helper MCU sits on the I2C bus at 0x2F on both boards. Writing a value to register
// 0x20 + channel sets that PWM channel's duty cycle in percent; channel 0 is the 5"'s backlight.
// Registers 0x00.. hold its battery readings (the battery reaches it, not the P4, through a
// 39k/100k divider on its ADC10; the charger's CHRG pin is on ADC11):
//   u32 ADC voltage, u32 battery voltage, u8 level, u8 state, u8 LED state (little-endian).
#define STC8_ADDR        0x2F
#define STC8_REG_PWM     0x20
#define STC8_PWM_BACKLIGHT 0
#define STC8_REG_BATTERY 0x00
#define STC8_BATTERY_LEN 11

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_stc8;   // NULL if the STC8 didn't answer

// 7" / 10.1": the backlight is PWM straight from a GPIO.
#define BL_GPIO   31
#define BL_PWM_HZ 30000
#define BL_RES    LEDC_TIMER_11_BIT

static esp_err_t pwm_backlight_init(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = BL_RES,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = BL_PWM_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "ledc timer");
    const ledc_channel_config_t ch = {
        .gpio_num = BL_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    return ledc_channel_config(&ch);
}

esp_err_t board_i2c_init(void)
{
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_PORT,
        .sda_io_num = I2C_SDA_GPIO,
        .scl_io_num = I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_bus), TAG, "i2c bus");
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = STC8_ADDR,
        .scl_speed_hz = 400000,
    };
#if CONFIG_SHACKCLOCK_BOARD_CROWPANEL_7_10
    // Only needed for the battery here, so carry on without it.
    if (i2c_master_probe(s_bus, STC8_ADDR, 50) == ESP_OK) {
        i2c_master_bus_add_device(s_bus, &dev_cfg, &s_stc8);
    } else {
        ESP_LOGW(TAG, "STC8 not found: no battery readings");
    }
    return pwm_backlight_init();
#else
    return i2c_master_bus_add_device(s_bus, &dev_cfg, &s_stc8);
#endif
}

static uint32_t le32(const uint8_t *b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }

esp_err_t board_battery(board_battery_t *out)
{
    *out = (board_battery_t){0};
    if (!s_stc8) return ESP_ERR_NOT_FOUND;
    // One register per read, as the STC8 expects.
    for (int i = 0; i < STC8_BATTERY_LEN; i++) {
        uint8_t reg = STC8_REG_BATTERY + i;
        HEALTH_ENTER("battery read");
        esp_err_t err = i2c_master_transmit_receive(s_stc8, &reg, 1, &out->raw[i], 1, 50);
        HEALTH_LEAVE();
        if (err != ESP_OK) return err;
    }
    out->adc_mv = le32(&out->raw[0]);
    out->bat_mv = le32(&out->raw[4]);
    out->level = out->raw[8];
    out->state = out->raw[9];
    out->led = out->raw[10];
    return ESP_OK;
}

i2c_master_bus_handle_t board_i2c_bus(void) { return s_bus; }

esp_err_t board_backlight(uint8_t percent)
{
    if (percent > 100) percent = 100;
#if CONFIG_SHACKCLOCK_BOARD_CROWPANEL_7_10
    uint32_t duty = ((1u << BL_RES) - 1) * percent / 100;
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty), TAG, "duty");
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
#else
    uint8_t buf[2] = {STC8_REG_PWM + STC8_PWM_BACKLIGHT, percent};
    HEALTH_ENTER("backlight write");
    esp_err_t err = i2c_master_transmit(s_stc8, buf, sizeof(buf), 100);
    HEALTH_LEAVE();
    return err;
#endif
}
