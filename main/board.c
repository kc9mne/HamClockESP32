#include "board.h"

#include "esp_check.h"

static const char *TAG = "board";

#define I2C_PORT     0
#define I2C_SDA_GPIO 45
#define I2C_SCL_GPIO 46

// The STC8 helper MCU sits on the I2C bus at 0x2F. Writing a value to register 0x20 + channel sets
// that PWM channel's duty cycle in percent; channel 0 is the LCD backlight.
#define STC8_ADDR        0x2F
#define STC8_REG_PWM     0x20
#define STC8_PWM_BACKLIGHT 0

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_stc8;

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
    return i2c_master_bus_add_device(s_bus, &dev_cfg, &s_stc8);
}

i2c_master_bus_handle_t board_i2c_bus(void) { return s_bus; }

esp_err_t board_backlight(uint8_t percent)
{
    uint8_t buf[2] = {STC8_REG_PWM + STC8_PWM_BACKLIGHT, percent > 100 ? 100 : percent};
    return i2c_master_transmit(s_stc8, buf, sizeof(buf), 1000);
}
