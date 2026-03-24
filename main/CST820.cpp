#include "CST820.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

CST820::CST820(gpio_num_t sda_pin, gpio_num_t scl_pin, gpio_num_t rst_pin, gpio_num_t int_pin)
{
    _sda = sda_pin;
    _scl = scl_pin;
    _rst = rst_pin;
    _int = int_pin;
    _bus_handle = nullptr;
    _dev_handle = nullptr;
}

void CST820::begin(void)
{
    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = _sda;
    bus_cfg.scl_io_num = _scl;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;
    i2c_new_master_bus(&bus_cfg, &_bus_handle);

    i2c_device_config_t dev_cfg = {};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = I2C_ADDR_CST820;
    dev_cfg.scl_speed_hz = 400000;
    i2c_master_bus_add_device(_bus_handle, &dev_cfg, &_dev_handle);

    // Int Pin Configuration
    if (_int != GPIO_NUM_NC)
    {
        gpio_set_direction(_int, GPIO_MODE_OUTPUT);
        gpio_set_level(_int, 1);
        vTaskDelay(1 / portTICK_PERIOD_MS);
        gpio_set_level(_int, 0);
        vTaskDelay(1 / portTICK_PERIOD_MS);
    }

    // Reset Pin Configuration
    if (_rst != GPIO_NUM_NC)
    {
        gpio_set_direction(_rst, GPIO_MODE_OUTPUT);
        gpio_set_level(_rst, 0);
        vTaskDelay(10 / portTICK_PERIOD_MS);
        gpio_set_level(_rst, 1);
        vTaskDelay(300 / portTICK_PERIOD_MS);
    }

    // Initialize Touch
    i2c_write(0xFE, 0XFF);
}

bool CST820::getTouch(uint16_t *x, uint16_t *y, uint8_t *gesture)
{
    bool FingerIndex = false;
    FingerIndex = (bool)i2c_read(0x02);

    *gesture = i2c_read(0x01);
    if (!(*gesture == SlideUp || *gesture == SlideDown))
    {
        *gesture = None;
    }

    uint8_t data[4];
    i2c_read_continuous(0x03, data, 4);
    *x = ((data[0] & 0x0f) << 8) | data[1];
    *y = ((data[2] & 0x0f) << 8) | data[3];

    return FingerIndex;
}

uint8_t CST820::i2c_read(uint8_t addr)
{
    uint8_t read_data = 0;
    i2c_master_transmit_receive(_dev_handle, &addr, 1, &read_data, 1, 1000);
    return read_data;
}

uint8_t CST820::i2c_read_continuous(uint8_t addr, uint8_t *data, uint32_t length)
{
    i2c_master_transmit_receive(_dev_handle, &addr, 1, data, length, 1000);
    return 0;
}

void CST820::i2c_write(uint8_t addr, uint8_t data)
{
    uint8_t send_data[2] = {addr, data};
    i2c_master_transmit(_dev_handle, send_data, 2, 1000);
}
