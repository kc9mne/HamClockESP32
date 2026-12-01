#include "board.h"

#include "driver/ledc.h"
#include "esp_check.h"
#include "health.h"
#include "sdkconfig.h"

static const char *TAG = "board";

#define I2C_PORT     0
#define I2C_SDA_GPIO 45
#define I2C_SCL_GPIO 46

// 5": the STC8 helper MCU sits on the I2C bus at 0x2F. Writing a value to register 0x20 + channel sets
// that PWM channel's duty cycle in percent; channel 0 is the LCD backlight.
#define STC8_ADDR        0x2F
#define STC8_REG_PWM     0x20
#define STC8_PWM_BACKLIGHT 0

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_stc8;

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
#if CONFIG_SHACKCLOCK_BOARD_CROWPANEL_7_10
    return pwm_backlight_init();
#else
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = STC8_ADDR,
        .scl_speed_hz = 400000,
    };
    return i2c_master_bus_add_device(s_bus, &dev_cfg, &s_stc8);
#endif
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
